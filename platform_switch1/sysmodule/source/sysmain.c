/*
 * SaveSync background module (Atmosphere sysmodule).
 *
 * Watches for the running game to close and syncs that title's save, and every
 * few minutes asks the hub whether another console uploaded something newer.
 * All decisions live in sched.c; all sync work lives in ../shared/app.c (the same
 * code the interactive app uses). This file only wires them to libnx.
 *
 * It never resolves conflicts on its own (policy=ask): it logs them and leaves
 * them for the interactive app.
 */
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <switch.h>

#include "app.h"
#include "log.h"
#include "sched.h"

#define INNER_HEAP_SIZE 0x200000 /* 2 MB: sockets' transfer memory + manifests + a few KB of state */
#define LOOP_NS 2000000000LL     /* look at the system every 2 seconds */
#define LOCK_STALE_S 900         /* an app.lock older than this is a crashed app's leftover */
#define VERSION "0.1.0"

u32 __nx_applet_type = AppletType_None;
u32 __nx_fs_num_sessions = 1;

void __libnx_initheap(void) {
    static char inner_heap[INNER_HEAP_SIZE];
    extern char *fake_heap_start;
    extern char *fake_heap_end;
    fake_heap_start = inner_heap;
    fake_heap_end = inner_heap + sizeof inner_heap;
}

static int g_have_pm, g_have_nifm, g_have_account, g_have_socket;

void __appInit(void) {
    Result rc;
    SocketInitConfig sc;

    rc = smInitialize();
    if (R_FAILED(rc)) diagAbortWithResult(MAKERESULT(Module_Libnx, LibnxError_InitFail_SM));

    rc = setsysInitialize();
    if (R_SUCCEEDED(rc)) {
        SetSysFirmwareVersion fw;
        if (R_SUCCEEDED(setsysGetFirmwareVersion(&fw)))
            hosversionSet(MAKEHOSVERSION(fw.major, fw.minor, fw.micro));
        setsysExit();
    }

    rc = fsInitialize();
    if (R_FAILED(rc)) diagAbortWithResult(MAKERESULT(Module_Libnx, LibnxError_InitFail_FS));
    fsdevMountSdmc();

    /* Everything below degrades gracefully (and is logged) instead of aborting. */
    g_have_pm = R_SUCCEEDED(pmdmntInitialize()) && R_SUCCEEDED(pminfoInitialize());
    g_have_nifm = R_SUCCEEDED(nifmInitialize(NifmServiceType_User));
    g_have_account = R_SUCCEEDED(accountInitialize(AccountServiceType_System)) ||
                     R_SUCCEEDED(accountInitialize(AccountServiceType_Application));

    sc = *socketGetDefaultInitConfig();
    sc.tcp_tx_buf_size = 0x4000;
    sc.tcp_rx_buf_size = 0x4000;
    sc.tcp_tx_buf_max_size = 0x10000;
    sc.tcp_rx_buf_max_size = 0x10000;
    sc.sb_efficiency = 1;
    sc.num_bsd_sessions = 1; /* only the main thread uses the network */
    g_have_socket = R_SUCCEEDED(socketInitialize(&sc));
    /* sm stays open: every DNS lookup (getaddrinfo) asks it for sfdnsres again */
}

void __appExit(void) {
    if (g_have_socket) socketExit();
    if (g_have_account) accountExit();
    if (g_have_nifm) nifmExit();
    if (g_have_pm) { pminfoExit(); pmdmntExit(); }
    fsdevUnmountAll();
    fsExit();
    smExit();
}

/* ---- facts about the system ---------------------------------------------- */
static uint64_t running_title(void) {
    u64 pid = 0, program = 0;
    if (!g_have_pm) return 0;
    if (R_FAILED(pmdmntGetApplicationProcessId(&pid))) return 0;   /* no game running */
    if (R_FAILED(pminfoGetProgramId(&program, pid))) return 0;
    return program;
}

static int online(void) {
    NifmInternetConnectionType type;
    u32 strength;
    NifmInternetConnectionStatus status;
    if (!g_have_nifm) return 0;
    if (R_FAILED(nifmGetInternetConnectionStatus(&type, &strength, &status))) return 0;
    return status == NifmInternetConnectionStatus_Connected;
}

/* True while the interactive app is open (and recently so). */
static int app_open(uint32_t now) {
    static int seen;
    static uint32_t since;
    if (!app_lock_held()) { seen = 0; return 0; }
    if (!seen) { seen = 1; since = now; }
    return (now - since) < LOCK_STALE_S;
}

/* ---- what the overlay reads and asks for --------------------------------- */
#define REQUEST_PATH "sdmc:/config/savesync/sync.request"
#define STATUS_PATH "sdmc:/config/savesync/status.ini"

static char g_state[48] = "starting", g_last[128] = "nothing yet";

static void write_status(void) {
    FILE *f = fopen(STATUS_PATH, "w");
    if (!f) return;
    fprintf(f, "[status]\nstate=%s\nlast=%s\n", g_state, g_last);
    fclose(f);
}

/* rewritten only on a change, to spare the SD card */
static void set_state(const char *s) {
    if (!strcmp(g_state, s)) return;
    snprintf(g_state, sizeof g_state, "%s", s);
    write_status();
}

static int game_started(void *user) { (void)user; return running_title() != 0; }

/* ---- what the sync code reports to ---------------------------------------- */
static void ui_log(void *user, const char *line) { (void)user; sslog("%s", line); }

static ss_action ui_conflict(void *user, const char *label, ss_manifest *local, ss_manifest *hub) {
    (void)user; (void)local; (void)hub;
    snprintf(g_last, sizeof g_last, "conflict, open the SaveSync app");
    sslog("CONFLICT: %s changed on this console and on the hub. Run the SaveSync app to choose.", label);
    return SS_NOTHING; /* never decide this unattended */
}

static void report(const char *what, int rc, const app_summary *s, int full) {
    if (rc != 0) {
        sslog("%s: could not run (config or profile problem)", what);
        snprintf(g_last, sizeof g_last, "could not run, see the log");
    } else if (s->synced || s->failed || s->skipped || full) {
        snprintf(g_last, sizeof g_last, "%d synced, %d unchanged, %d skipped, %d failed", s->synced,
                 s->unchanged, s->skipped, s->failed);
        sslog("%s: %s", what, g_last);
    }
}

int main(void) {
    app_ui ui;
    sched_t sch;
    const app_settings *set;

    memset(&ui, 0, sizeof ui);
    ui.log = ui_log;
    ui.ask_conflict = ui_conflict;
    ui.should_stop = game_started;

    sslog("SaveSync background module " VERSION " started (pm=%d nifm=%d account=%d socket=%d)",
          g_have_pm, g_have_nifm, g_have_account, g_have_socket);

    sched_init(&sch, 60, 5, 5 * 60);
    if (g_have_account && app_init(APP_CONFIG, &ui) == 0) {   /* take timing from the config */
        set = app_get_settings();
        sched_init(&sch, (uint32_t)set->boot_delay_s, (uint32_t)set->exit_delay_s,
                   (uint32_t)set->interval_min * 60u);
    }
    sslog("first full pass in %us; hub check every %us", (unsigned)sch.boot_delay_s, (unsigned)sch.interval_s);

    for (;;) {
        uint32_t now = sslog_uptime_s();
        uint64_t title = running_title();
        int net = online(), blocked = app_open(now);
        sched_action a;

        if (ss_file_exists(REQUEST_PATH) && unlink(REQUEST_PATH) == 0) {
            sslog("Sync requested");
            sched_request_full(&sch, now);
        }
        a = sched_step(&sch, now, title, net, blocked);

        if (a.kind != SCHED_NONE) {
            app_summary sum;
            int rc, retry;
            memset(&sum, 0, sizeof sum);
            set_state("syncing");

            rc = g_have_account ? app_init(APP_CONFIG, &ui) : -1;   /* picks up config edits */
            if (rc == 0) {
                set = app_get_settings();
                sched_configure(&sch, (uint32_t)set->exit_delay_s, (uint32_t)set->interval_min * 60u, now);
                switch (a.kind) {
                case SCHED_SYNC_ALL:
                    sslog("Full pass...");
                    rc = app_sync_all(&ui, &sum);
                    report("Full pass", rc, &sum, 1);
                    break;
                case SCHED_SYNC_TITLE:
                    sslog("Game %016llX closed - syncing its save", (unsigned long long)a.tid);
                    rc = app_sync_title(a.tid, &ui, &sum);
                    report("Game sync", rc, &sum, 0);
                    break;
                default:
                    rc = app_sync_hub_changes(&ui, &sum);
                    report("Hub check", rc, &sum, 0);
                    break;
                }
            }
            retry = (rc != 0) || sum.retry > 0;
            sched_done(&sch, a, sslog_uptime_s(), retry);
            write_status();
        } else {
            set_state(title ? "waiting for the game to close" : !net ? "offline"
                      : blocked ? "app is open" : "idle");
        }
        svcSleepThread(LOOP_NS);
    }
    return 0;
}
