/*
 * SaveSync background plugin for Switch 2 (kaiHEN).
 *
 * The Switch 2 counterpart of ../../../platform_switch1/sysmodule: the same
 * scheduler (sched.c) and sync code (app.c), wired to kaiHEN's plugin runtime.
 * Ultrahand controls it through ../ultrahand/package.ini: it starts and stops
 * the plugin, drops sync.request to ask for a pass, and shows status.ini.
 * Conflicts are never decided here; run the SaveSync app for those.
 */
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <switch.h>
#include <kaihen/plugin.h>

#include "app.h"
#include "log.h"
#include "sched.h"

#define LOOP_NS 2000000000ULL
#define STACK_SIZE 0x20000
#define LOCK_STALE_S 900
#define REQUEST_PATH "sdmc:/config/savesync/sync.request"
#define STATUS_PATH "sdmc:/config/savesync/status.ini"

u32 __nx_applet_type = AppletType_None;
size_t __nx_heap_size = 0x400000;

/* the plugin runtime replaces libounce's application setup */
void __appInit(void) {}
void __appExit(void) {}

static int g_have_pm, g_have_nifm, g_have_account, g_have_socket;
static char g_state[48] = "starting", g_last[128] = "nothing yet";

/* read by the Ultrahand package; rewritten only when something changes */
static void write_status(void) {
    FILE *f = fopen(STATUS_PATH, "w");
    if (!f) return;
    fprintf(f, "[status]\nstate=%s\nlast=%s\n", g_state, g_last);
    fclose(f);
}

static void set_state(const char *s) {
    if (!strcmp(g_state, s)) return;
    snprintf(g_state, sizeof g_state, "%s", s);
    write_status();
}

/* ---- services ------------------------------------------------------------ */
static void services_init(void) {
    SocketInitConfig sc;

    if (R_SUCCEEDED(setsysInitialize())) {
        SetSysFirmwareVersion fw;
        if (R_SUCCEEDED(setsysGetFirmwareVersion(&fw)))
            hosversionSet(MAKEHOSVERSION(fw.major, fw.minor, fw.micro));
        setsysExit();
    }
    g_have_pm = R_SUCCEEDED(pmdmntInitialize());
    g_have_nifm = R_SUCCEEDED(nifmInitialize(NifmServiceType_User));
    g_have_account = R_SUCCEEDED(accountInitialize(AccountServiceType_System)) ||
                     R_SUCCEEDED(accountInitialize(AccountServiceType_Application));

    sc = *socketGetDefaultInitConfig();
    sc.tcp_tx_buf_size = 0x4000;
    sc.tcp_rx_buf_size = 0x4000;
    sc.tcp_tx_buf_max_size = 0x10000;
    sc.tcp_rx_buf_max_size = 0x10000;
    sc.sb_efficiency = 1;
    g_have_socket = R_SUCCEEDED(socketInitialize(&sc));
}

static void services_exit(void) {
    if (g_have_socket) socketExit();
    if (g_have_account) accountExit();
    if (g_have_nifm) nifmExit();
    if (g_have_pm) pmdmntExit();
}

/* ---- facts about the system ---------------------------------------------- */
/* HEN tells the plugin which game is running (suspended ones included). PM is a
 * second opinion for a kaiHEN that doesn't send that yet. */
static uint64_t running_title(void) {
    u64 program = pluginRunningApplication(), pid = 0;
    if (program || !g_have_pm) return program;
    if (R_FAILED(pmdmntGetApplicationProcessId(&pid)) || !pid) return 0;
    if (R_FAILED(pmdmntGetProgramId(&program, pid))) return 0;
    return program;
}

static int online(void) {
    NifmInternetConnectionType type;
    u32 strength;
    NifmInternetConnectionStatus status;
    if (!g_have_nifm || !g_have_socket) return 0;
    if (R_FAILED(nifmGetInternetConnectionStatus(&type, &strength, &status))) return 0;
    return status == NifmInternetConnectionStatus_Connected;
}

/* true while the interactive app is open (and recently so) */
static int app_open(uint32_t now) {
    static int seen;
    static uint32_t since;
    if (!app_lock_held()) { seen = 0; return 0; }
    if (!seen) { seen = 1; since = now; }
    return (now - since) < LOCK_STALE_S;
}

/* ---- what the sync code reports to --------------------------------------- */
static void ui_log(void *user, const char *line) { (void)user; sslog("%s", line); }

static ss_action ui_conflict(void *user, const char *label, ss_manifest *local, ss_manifest *hub) {
    (void)user; (void)local; (void)hub;
    sslog("CONFLICT: %s changed here and on the hub. Run the SaveSync app to choose.", label);
    snprintf(g_last, sizeof g_last, "conflict, open the SaveSync app");
    return SS_NOTHING;
}

static void run_action(sched_t *sch, sched_action a, app_ui *ui) {
    app_summary sum;
    const app_settings *set;
    int rc;

    memset(&sum, 0, sizeof sum);
    set_state("syncing");
    rc = g_have_account ? app_init(APP_CONFIG, ui) : -1; /* picks up config edits */
    if (rc == 0) {
        set = app_get_settings();
        sched_configure(sch, (uint32_t)set->exit_delay_s, (uint32_t)set->interval_min * 60u, sslog_uptime_s());
        if (a.kind == SCHED_SYNC_ALL) rc = app_sync_all(ui, &sum);
        else if (a.kind == SCHED_SYNC_TITLE) rc = app_sync_title(a.tid, ui, &sum);
        else rc = app_sync_hub_changes(ui, &sum);
    }
    if (rc != 0) {
        snprintf(g_last, sizeof g_last, "could not run, see the log");
        sslog("Could not run (config or profile problem)");
    } else if (sum.synced || sum.failed || sum.skipped || a.kind == SCHED_SYNC_ALL) {
        snprintf(g_last, sizeof g_last, "%d synced, %d unchanged, %d skipped, %d failed",
                 sum.synced, sum.unchanged, sum.skipped, sum.failed);
        sslog("Pass: %s", g_last);
    }
    sched_done(sch, a, sslog_uptime_s(), rc != 0 || sum.retry > 0);
    write_status();
}

/* ---- main loop ------------------------------------------------------------ */
static void run(Handle exit_event) {
    app_ui ui;
    sched_t sch;
    uint64_t last_title = 0;

    memset(&ui, 0, sizeof ui);
    ui.log = ui_log;
    ui.ask_conflict = ui_conflict;

    sslog("SaveSync plugin started (pm=%d nifm=%d account=%d socket=%d)",
          g_have_pm, g_have_nifm, g_have_account, g_have_socket);

    sched_init(&sch, 60, 5, 5 * 60);
    if (g_have_account && app_init(APP_CONFIG, &ui) == 0) {
        const app_settings *set = app_get_settings();
        sched_init(&sch, (uint32_t)set->boot_delay_s, (uint32_t)set->exit_delay_s,
                   (uint32_t)set->interval_min * 60u);
    }

    /* the exit event doubles as the loop's timer */
    while (R_FAILED(svcWaitSynchronizationSingle(exit_event, LOOP_NS))) {
        uint32_t now = sslog_uptime_s();
        uint64_t title = running_title();
        int net = online(), blocked = app_open(now);
        sched_action a;

        if (title != last_title) { /* also shows in the log that detection works */
            if (title) sslog("Game %016llX running", (unsigned long long)title);
            else sslog("Game closed");
            last_title = title;
        }
        if (ss_file_exists(REQUEST_PATH) && unlink(REQUEST_PATH) == 0) {
            sslog("Sync requested");
            sched_request_full(&sch, now);
        }
        a = sched_step(&sch, now, title, net, blocked);
        if (a.kind != SCHED_NONE) run_action(&sch, a, &ui);
        else set_state(title ? "waiting for the game to close" : !net ? "offline"
                       : blocked ? "app is open" : "idle");
    }
    sslog("Stopping");
    set_state("stopped");
}

static Result no_commands(u32 command_id, const void *input, size_t input_size,
                          void *output, size_t *output_size, void *context) {
    (void)command_id; (void)input; (void)input_size; (void)output; (void)output_size; (void)context;
    return MAKERESULT(Module_Libnx, LibnxError_BadInput);
}

static int plugin_main(void *context) {
    Handle ready = INVALID_HANDLE, control = INVALID_HANDLE, exit_event = INVALID_HANDLE;
    PluginService service;
    Result rc;
    (void)context;

    memset(&service, 0, sizeof service);
    /* the service is what lets HEN tell us the running game and ask us to exit */
    rc = pluginRuntimeInitializeWithService(&ready, &control);
    if (R_FAILED(rc)) return (int)rc;
    rc = fsInitialize();
    if (R_SUCCEEDED(rc)) rc = fsdevMountSdmc();
    if (R_SUCCEEDED(rc)) rc = pluginServiceStart(&service, control, no_commands, NULL);
    if (R_SUCCEEDED(rc)) rc = pluginServiceAcceptExit(&service, &exit_event);
    if (R_SUCCEEDED(rc)) rc = svcSignalEvent(ready);
    if (R_SUCCEEDED(rc)) {
        services_init();
        run(exit_event);
        services_exit();
    }
    if (service.started) pluginServiceStop(&service);
    fsdevUnmountAll();
    fsExit();
    pluginRuntimeExit();
    return (int)rc;
}

int main(void) {
    /* the main thread's stack is only 8 KiB */
    return pluginRunWithStack(plugin_main, NULL, STACK_SIZE);
}
