#include "app.h"

#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <switch.h>

#include "prefs.h"

#define SAVE_DEV "save"
#define SAVE_ROOT "save:/"

static prefs_t g_cfg;        /* the parsed config.ini (static: keeps the small stack of background hosts free) */
static ss_http_cfg g_http;   /* hub address/token, derived from g_cfg */
static app_settings g_set;   /* background timing, derived from g_cfg */

typedef struct { const app_ui *ui; char label[160]; uint32_t conflict_hub_version; } run_ctx;

/* ---- small helpers ----------------------------------------------------- */
static void say(const app_ui *ui, const char *fmt, ...) {
    char b[240];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    if (ui && ui->log) ui->log(ui->user, b);
}

static int mkparent(const char *file) {
    char b[1024];
    char *s;
    if (strlen(file) >= sizeof b) return SS_ERR_ARG;
    strcpy(b, file);
    s = strrchr(b, '/');
    if (!s) return SS_OK;
    *s = 0;
    return ss_mkdirs(b);
}

/* ---- console accounts -------------------------------------------------- */
typedef struct { AccountUid uid; char nick[0x21]; } con_user;

static int list_users(con_user *out, int max) {
    AccountUid uids[ACC_USER_LIST_SIZE];
    s32 total = 0;
    int i, n = 0;
    if (R_FAILED(accountListAllUsers(uids, ACC_USER_LIST_SIZE, &total))) return -1;
    for (i = 0; i < total && n < max; i++) {
        AccountProfile prof;
        AccountProfileBase base;
        AccountUserData ud;
        memset(&base, 0, sizeof base);
        memset(&ud, 0, sizeof ud);
        if (R_FAILED(accountGetProfile(&prof, uids[i]))) continue;
        if (R_SUCCEEDED(accountProfileGet(&prof, &ud, &base))) {
            out[n].uid = uids[i];
            memcpy(out[n].nick, base.nickname, 0x20); /* not guaranteed NUL-terminated */
            out[n].nick[0x20] = 0;
            n++;
        }
        accountProfileClose(&prof);
    }
    return n;
}


/* ---- what to sync: discovery ------------------------------------------- */
typedef struct { uint64_t tid; int user; uint32_t hub_ver; } job_t;

static int cmp_job(const void *x, const void *y) {
    const job_t *a = (const job_t *)x, *b = (const job_t *)y;
    if (a->user != b->user) return a->user < b->user ? -1 : 1;
    return a->tid < b->tid ? -1 : (a->tid > b->tid);
}

static int is_excluded(uint64_t tid) {
    int i;
    for (i = 0; i < g_cfg.nexcl; i++)
        if (g_cfg.excl[i].tid == tid) return 1;
    return 0;
}

static int add_job_v(job_t **jobs, size_t *n, size_t *cap, uint64_t tid, int user, uint32_t ver) {
    size_t i;
    for (i = 0; i < *n; i++)
        if ((*jobs)[i].tid == tid && (*jobs)[i].user == user) return 0; /* dedupe */
    if (*n == *cap) {
        size_t nc = *cap ? *cap * 2 : 32;
        job_t *p = (job_t *)realloc(*jobs, nc * sizeof **jobs);
        if (!p) return -1;
        *jobs = p;
        *cap = nc;
    }
    (*jobs)[*n].tid = tid;
    (*jobs)[*n].user = user;
    (*jobs)[*n].hub_ver = ver;
    (*n)++;
    return 0;
}
static int add_job(job_t **jobs, size_t *n, size_t *cap, uint64_t tid, int user) {
    return add_job_v(jobs, n, cap, tid, user, 0);
}

/* Every account save on this console that belongs to one of the profiles we
 * sync. Only real per-profile save archives count: BCAT, device, cache and
 * system saves are ignored. */
static Result g_scan_rc; /* why the last scan failed, for the user */

static int discover_saves(const con_user *users, const int *use, int nu,
                          job_t **jobs, size_t *n, size_t *cap) {
    FsSaveDataInfoReader rd;
    FsSaveDataInfo buf[32];
    g_scan_rc = fsOpenSaveDataInfoReader(&rd, FsSaveDataSpaceId_User);
    if (R_FAILED(g_scan_rc)) return -1;
    for (;;) {
        s64 total = 0;
        s64 i;
        if (R_FAILED(fsSaveDataInfoReaderRead(&rd, buf, 32, &total)) || total <= 0) break;
        for (i = 0; i < total; i++) {
            int u;
            if (buf[i].save_data_type != FsSaveDataType_Account) continue;
            if (buf[i].application_id == 0 || is_excluded(buf[i].application_id)) continue;
            for (u = 0; u < nu; u++) {
                if (!use[u]) continue;
                if (users[u].uid.uid[0] == buf[i].uid.uid[0] &&
                    users[u].uid.uid[1] == buf[i].uid.uid[1]) {
                    if (add_job(jobs, n, cap, buf[i].application_id, u) != 0) {
                        fsSaveDataInfoReaderClose(&rd);
                        return -1;
                    }
                    break;
                }
            }
        }
    }
    fsSaveDataInfoReaderClose(&rd);
    return 0;
}

/* Best-effort display name from the system's installed-title data; falls back
 * to the hex ID. Never affects what gets synced. */
#ifdef SS_NO_NS /* sysmodule build: no name lookup, hex IDs only */
static void title_name(uint64_t tid, char *out, size_t n) { snprintf(out, n, "%016" PRIX64, tid); }
#else
static NsApplicationControlData *g_ctl; /* ~147 KB: heap, allocated once */

/* The NACP's first 16 entries are the title in each language: 0x300 bytes apiece, the name in the
 * first 0x200 (the rest is the publisher). Read it by layout rather than by member name: libnx and
 * libounce don't agree on what the struct's members are called. */
#define NACP_LANGS 16
#define NACP_LANG_SIZE 0x300

static void title_name(uint64_t tid, char *out, size_t n) {
    u64 got = 0;
    int i;
    snprintf(out, n, "%016" PRIX64, tid);
    if (!g_ctl) return;
    if (R_FAILED(nsGetApplicationControlData(NsApplicationControlSource_Storage, tid, g_ctl,
                                             sizeof *g_ctl, &got)) ||
        got < (u64)NACP_LANGS * NACP_LANG_SIZE)
        return;
    for (i = 0; i < NACP_LANGS; i++) {
        const char *name = (const char *)&g_ctl->nacp + (size_t)i * NACP_LANG_SIZE;
        if (name[0]) { /* use the first language the game filled in */
            snprintf(out, n, "%.60s", name);
            return;
        }
    }
}
#endif

static const char *config_name(uint64_t tid) {
    int i;
    for (i = 0; i < g_cfg.ntitles; i++)
        if (g_cfg.titles[i].tid == tid && g_cfg.titles[i].name[0]) return g_cfg.titles[i].name;
    return NULL;
}

/* ---- save archive access ----------------------------------------------- */
static Result mount_save(uint64_t tid, AccountUid uid) {
    FsSaveDataAttribute attr;
    FsFileSystem fs;
    Result rc;
    memset(&attr, 0, sizeof attr);
    attr.application_id = tid;
    attr.uid = uid;
    attr.save_data_type = FsSaveDataType_Account;
    rc = fsOpenSaveDataFileSystem(&fs, FsSaveDataSpaceId_User, &attr);
    if (R_FAILED(rc)) return rc;
    if (fsdevMountDevice(SAVE_DEV, fs) < 0) {
        fsFsClose(&fs);
        return 0xFFFF; /* devoptab mount failed */
    }
    return 0;
}

static void unmount_save(void) { fsdevUnmountDevice(SAVE_DEV); }

/* A save archive journals its writes and can only hold so much before a commit. Changes up to
 * this size are committed together; anything bigger goes in parts. */
#define SAVE_BATCH (512 * 1024)

static int commit_save(const app_ui *ui) {
    Result rc = fsdevCommitDevice(SAVE_DEV);
    if (R_SUCCEEDED(rc)) return SS_OK;
    say(ui, "  could not commit the save (0x%X)", (unsigned)rc);
    return SS_ERR_IO;
}

/*
 * Runs inside ss_sync_title after a pull was applied to the work dir and
 * BEFORE the sync state is recorded. Writes only what differs into the save
 * archive. If anything fails, what wasn't committed rolls back on unmount and
 * the engine keeps the pull pending, so the next run finishes it instead of
 * pushing a half-written or stale save.
 */
static int write_back(void *user, const char *work) {
    run_ctx *ctx = (run_ctx *)user;
    ss_manifest W, S, writes, deletes;
    uint64_t unsaved = 0;
    size_t i;
    int rc;

    if ((rc = ss_scan_dir(work, &W)) != SS_OK) return rc;
    if ((rc = ss_scan_dir(SAVE_ROOT, &S)) != SS_OK) { ss_manifest_free(&W); return rc; }
    ss_manifest_diff(&S, &W, &writes, &deletes);

    /* deletions first: they free room for what comes next */
    for (i = 0; rc == SS_OK && i < deletes.n; i++) {
        char dst[1024];
        if (snprintf(dst, sizeof dst, SAVE_ROOT "%s", deletes.e[i].path) >= (int)sizeof dst) {
            rc = SS_ERR_ARG;
            break;
        }
        unlink(dst);
    }
    if (rc == SS_OK && deletes.n) rc = commit_save(ctx->ui);

    for (i = 0; rc == SS_OK && i < writes.n; i++) {
        char src[1024], dst[1024];
        if (snprintf(src, sizeof src, "%s/%s", work, writes.e[i].path) >= (int)sizeof src ||
            snprintf(dst, sizeof dst, SAVE_ROOT "%s", writes.e[i].path) >= (int)sizeof dst) {
            rc = SS_ERR_ARG; /* never write to a truncated path */
            break;
        }
        if (unsaved && unsaved + writes.e[i].size > SAVE_BATCH) {
            if ((rc = commit_save(ctx->ui)) != SS_OK) break;
            unsaved = 0;
        }
        errno = 0;
        if ((rc = mkparent(dst)) == SS_OK) rc = ss_copy_file(src, dst);
        if (rc != SS_OK) say(ctx->ui, "  could not write %s (errno %d)", writes.e[i].path, errno);
        unsaved += writes.e[i].size;
    }
    if (rc == SS_OK && unsaved) rc = commit_save(ctx->ui);
    if (rc == SS_OK)
        say(ctx->ui, "  wrote %u file(s), removed %u", (unsigned)writes.n, (unsigned)deletes.n);
    ss_manifest_free(&W); ss_manifest_free(&S);
    ss_manifest_free(&writes); ss_manifest_free(&deletes);
    return rc;
}

static ss_action on_conflict(void *user, const char *key, ss_manifest *l, ss_manifest *h) {
    run_ctx *ctx = (run_ctx *)user;
    (void)key;
    ctx->conflict_hub_version = h->version;
    if (!ctx->ui || !ctx->ui->ask_conflict) return SS_NOTHING;
    return ctx->ui->ask_conflict(ctx->ui->user, ctx->label, l, h);
}

/* ---- things we have decided not to retry until something changes --------
 * A conflict nobody resolved, or a title with no save on this console, would
 * otherwise be re-attempted (mount, copy, hash) and re-logged on every pass. */
#define MAX_SKIP 128
typedef struct { char key[96]; uint32_t ver; } skip_t;
static skip_t g_skip[MAX_SKIP];
static int g_nskip;

static void skip_add(const char *key, uint32_t ver) {
    int i;
    if (ver == 0) return; /* unknown hub version: can't tell when it changes */
    for (i = 0; i < g_nskip; i++)
        if (!strcmp(g_skip[i].key, key)) { g_skip[i].ver = ver; return; }
    if (g_nskip == MAX_SKIP) {
        memmove(&g_skip[0], &g_skip[1], (MAX_SKIP - 1) * sizeof g_skip[0]);
        g_nskip--;
    }
    snprintf(g_skip[g_nskip].key, sizeof g_skip[0].key, "%s", key);
    g_skip[g_nskip].ver = ver;
    g_nskip++;
}
static int skip_has(const char *key, uint32_t ver) {
    int i;
    for (i = 0; i < g_nskip; i++)
        if (g_skip[i].ver == ver && !strcmp(g_skip[i].key, key)) return 1;
    return 0;
}
static void skip_clear_tid(uint64_t tid) {
    char pfx[20];
    int i = 0;
    snprintf(pfx, sizeof pfx, "%016" PRIX64, tid);
    while (i < g_nskip) {
        if (!strncmp(g_skip[i].key, pfx, 16)) {
            memmove(&g_skip[i], &g_skip[i + 1], (size_t)(g_nskip - i - 1) * sizeof g_skip[0]);
            g_nskip--;
        } else i++;
    }
}

/* ---- one title for one user -------------------------------------------- */
typedef enum {
    OUT_UNCHANGED, OUT_SYNCED,
    OUT_NOSAVE,    /* this profile has no save for the title */
    OUT_CONFLICT,  /* both changed; left for the user */
    OUT_BUSY,      /* couldn't open the save (game probably still running): retry soon */
    OUT_FAILED, OUT_NO_NETWORK
} outcome;

static outcome sync_one(const app_ui *ui, uint64_t tid, const char *name, const con_user *u,
                        const char *alias, uint32_t hub_ver) {
    char key[96], work[256], state[256];
    run_ctx ctx;
    ss_transport tr = ss_http_transport(&g_http);
    ss_config cfg;
    ss_result res;
    Result mrc;
    int rc;
    outcome out;

    snprintf(key, sizeof key, "%016" PRIX64 "_%s", tid, alias);
    snprintf(work, sizeof work, APP_ROOT "/work/%s", key);
    snprintf(state, sizeof state, APP_ROOT "/state/%s", key);
    memset(&ctx, 0, sizeof ctx);
    ctx.ui = ui;
    snprintf(ctx.label, sizeof ctx.label, "%.80s [%.32s]", name, u->nick);

    mrc = mount_save(tid, u->uid);
    if (R_FAILED(mrc)) {
        /* Atmosphere adds extra detail in the top 10 bits (seen as 0x8207D402 /
         * 0x8287D402 on hardware), so compare only module+description. */
        if ((mrc & 0x3FFFFF) == 0x7D402) { /* FS "target not found": no save for this profile+title */
            say(ui, "%s: no save to sync (0x%X)", ctx.label, (unsigned)mrc);
            skip_add(key, hub_ver);
            return OUT_NOSAVE;
        }
        say(ui, "%s: cannot open save (0x%X) - is the game still running? Close it first.",
            ctx.label, (unsigned)mrc);
        return OUT_BUSY;
    }

    /* mirror the live save into the work dir */
    ss_rmtree(work);
    if (ss_mkdirs(work) != SS_OK || (rc = ss_copy_tree(SAVE_ROOT, work)) != SS_OK) {
        say(ui, "%s: could not read save", ctx.label);
        unmount_save();
        ss_rmtree(work);
        return OUT_FAILED;
    }

    memset(&cfg, 0, sizeof cfg);
    cfg.device = g_cfg.device;
    cfg.keep_backups = g_cfg.keep_backups;
    cfg.policy = g_cfg.policy == PREFS_POL_LOCAL ? SS_POLICY_LOCAL_WINS : SS_POLICY_HUB_WINS;
    cfg.user = &ctx;
    cfg.after_pull = write_back;
    if (g_cfg.policy == PREFS_POL_ASK) cfg.on_conflict = on_conflict;

    say(ui, "%s: syncing...", ctx.label);
    rc = ss_sync_title(&tr, &cfg, key, work, state, &res);
    unmount_save(); /* also discards anything not committed */
    ss_rmtree(work); /* don't leave a plaintext copy of every save on the SD card */

    if (rc == SS_ERR_SKIPPED) {
        say(ui, "  skipped: conflict left unresolved");
        skip_add(key, ctx.conflict_hub_version);
        return OUT_CONFLICT;
    }
    if (rc != SS_OK) {
        say(ui, "  FAILED: %s", ss_strerror(rc));
        return (rc == SS_ERR_NET || rc == SS_ERR_AUTH) ? OUT_NO_NETWORK : OUT_FAILED;
    }
    switch (res.action) {
    case SS_NOTHING: say(ui, "  already in sync (v%u)", (unsigned)res.version); out = OUT_UNCHANGED; break;
    case SS_PUSH:    say(ui, "  uploaded -> v%u (%u file(s))", (unsigned)res.version, (unsigned)res.files_up); out = OUT_SYNCED; break;
    case SS_PULL:    say(ui, "  downloaded v%u (%u file(s))%s", (unsigned)res.version, (unsigned)res.files_down,
                         res.backed_up ? ", old save backed up" : ""); out = OUT_SYNCED; break;
    case SS_ADOPT:   say(ui, "  matched hub v%u", (unsigned)res.version); out = OUT_SYNCED; break;
    default:
        say(ui, "  conflict resolved: %s version kept -> v%u%s",
            res.conflict_winner == SS_PUSH ? "this console's" : "hub's",
            (unsigned)res.version, res.backed_up ? " (old save backed up)" : "");
        out = OUT_SYNCED;
    }
    return out;
}

/* ---- session state: config + this console's profiles --------------------- */
static con_user g_users[ACC_USER_LIST_SIZE];
static char g_aliases[ACC_USER_LIST_SIZE][48];
static int g_use[ACC_USER_LIST_SIZE];
static int g_nu;
static int g_ready;

const app_settings *app_get_settings(void) { return &g_set; }

/* Parse the config and read the console's profiles. Cheap; call before every
 * pass so config edits take effect without restarting anything. */
int app_init(const char *config_path, const app_ui *ui) {
    char *text = NULL, err[160] = "";
    size_t len;
    int u;

    g_ready = 0;
    if (ss_read_file(config_path, &text, &len) != SS_OK) {
        say(ui, "Cannot read %s", config_path);
        say(ui, "Copy config.example.ini there and edit it.");
        return -1;
    }
    if (prefs_parse(text, &g_cfg, 1, err, sizeof err) != 0) {
        say(ui, "%s", err);
        free(text);
        return -1;
    }
    free(text);
    memset(&g_http, 0, sizeof g_http);
    snprintf(g_http.host, sizeof g_http.host, "%s", g_cfg.host);
    snprintf(g_http.port, sizeof g_http.port, "%s", g_cfg.port);
    snprintf(g_http.token, sizeof g_http.token, "%s", g_cfg.token);
    g_set.interval_min = g_cfg.interval_min;
    g_set.boot_delay_s = g_cfg.boot_delay_s;
    g_set.exit_delay_s = g_cfg.exit_delay_s;

    g_nu = list_users(g_users, ACC_USER_LIST_SIZE);
    if (g_nu <= 0) { say(ui, "Could not read user profiles."); return -1; }

    /* which profiles sync, and under what shared name */
    for (u = 0; u < g_nu; u++) {
        int m;
        g_use[u] = 0;
        if (g_cfg.nusers > 0) {
            for (m = 0; m < g_cfg.nusers; m++)
                if (!strcmp(g_cfg.users[m].nick, g_users[u].nick)) {
                    snprintf(g_aliases[u], sizeof g_aliases[u], "%s", g_cfg.users[m].alias);
                    g_use[u] = 1;
                    break;
                }
        } else {
            prefs_alias_from(g_users[u].nick, g_aliases[u], sizeof g_aliases[u]);
            g_use[u] = 1;
        }
    }
    g_ready = 1;
    return 0;
}

static int title_allowed(uint64_t tid) {
    int i;
    if (is_excluded(tid)) return 0;
    if (g_cfg.ntitles == 0) return 1;
    for (i = 0; i < g_cfg.ntitles; i++)
        if (g_cfg.titles[i].tid == tid) return 1;
    return 0;
}

static void run_jobs(const job_t *jobs, size_t n, const app_ui *ui, app_summary *sum) {
    size_t i;
    int stop = 0;
#ifndef SS_NO_NS
    g_ctl = (NsApplicationControlData *)malloc(sizeof *g_ctl); /* NULL is fine: hex names */
#endif
    for (i = 0; i < n && !stop; i++) {
        char name[96];
        const char *cn = config_name(jobs[i].tid);
        if (cn) snprintf(name, sizeof name, "%.80s", cn);
        else title_name(jobs[i].tid, name, sizeof name);

        if (ui->should_stop && ui->should_stop(ui->user)) {
            say(ui, "A game is starting - stopping the pass.");
            sum->retry++;
            break;
        }

        switch (sync_one(ui, jobs[i].tid, name, &g_users[jobs[i].user],
                         g_aliases[jobs[i].user], jobs[i].hub_ver)) {
        case OUT_UNCHANGED: sum->unchanged++; break;
        case OUT_SYNCED: sum->synced++; break;
        case OUT_NOSAVE:
        case OUT_CONFLICT: sum->skipped++; break;
        case OUT_BUSY: sum->skipped++; sum->retry++; break;
        case OUT_NO_NETWORK:
            sum->failed++;
            sum->retry++;
            say(ui, "Hub unreachable or token rejected - stopping. Check host, port and token in Settings.");
            stop = 1;
            break;
        default: sum->failed++; sum->retry++; break;
        }
    }
#ifndef SS_NO_NS
    free(g_ctl);
    g_ctl = NULL;
#endif
}

/* Every save on the console (or the config's title list), for every synced profile. */
int app_sync_all(const app_ui *ui, app_summary *sum) {
    size_t njobs = 0, cap = 0;
    job_t *jobs = NULL;
    int u;

    memset(sum, 0, sizeof *sum);
    if (!g_ready) return -1;
    g_nskip = 0; /* an explicit full pass re-examines everything */

    if (g_cfg.ntitles > 0) {
        int t;
        for (u = 0; u < g_nu; u++)
            for (t = 0; t < g_cfg.ntitles; t++)
                if (g_use[u] && !is_excluded(g_cfg.titles[t].tid) &&
                    add_job(&jobs, &njobs, &cap, g_cfg.titles[t].tid, u) != 0) {
                    say(ui, "Out of memory."); free(jobs); return -1;
                }
        say(ui, "Syncing the %u title(s) listed in the config.", (unsigned)njobs);
    } else {
        if (discover_saves(g_users, g_use, g_nu, &jobs, &njobs, &cap) != 0) {
            say(ui, "Could not scan the console's saves (0x%X).", (unsigned)g_scan_rc);
            say(ui, "Add title = <16-digit id> lines to config.ini to sync specific games instead.");
            free(jobs);
            return -1;
        }
        say(ui, "Found %u save(s) on this console.", (unsigned)njobs);
    }
    if (njobs > 1) qsort(jobs, njobs, sizeof *jobs, cmp_job);
    run_jobs(jobs, njobs, ui, sum);
    free(jobs);
    return 0;
}

/* One title, every synced profile: what to run when a game closes. */
int app_sync_title(uint64_t tid, const app_ui *ui, app_summary *sum) {
    size_t njobs = 0, cap = 0;
    job_t *jobs = NULL;
    int u;

    memset(sum, 0, sizeof *sum);
    if (!g_ready) return -1;
    if (!title_allowed(tid)) return 0;
    skip_clear_tid(tid); /* the local save may have just changed */
    for (u = 0; u < g_nu; u++)
        if (g_use[u] && add_job(&jobs, &njobs, &cap, tid, u) != 0) { free(jobs); return -1; }
    run_jobs(jobs, njobs, ui, sum);
    free(jobs);
    return 0;
}

/* Version this console last synced for a key (0 = never). */
static uint32_t local_base_version(const char *key) {
    char p[300], line[64];
    unsigned v = 0;
    FILE *f;
    snprintf(p, sizeof p, APP_ROOT "/state/%s/state.txt", key);
    f = fopen(p, "rb");
    if (!f) return 0;
    if (!fgets(line, sizeof line, f) || sscanf(line, "version %u", &v) != 1) v = 0;
    fclose(f);
    return v;
}

static int parse_key(const char *key, uint64_t *tid, const char **alias) {
    char hex[17];
    char *end;
    size_t i;
    if (strlen(key) < 18 || key[16] != '_') return 0;
    for (i = 0; i < 16; i++) if (!isxdigit((unsigned char)key[i])) return 0;
    memcpy(hex, key, 16);
    hex[16] = 0;
    *tid = strtoull(hex, &end, 16);
    *alias = key + 17;
    return *end == 0;
}

/* One cheap request: which hub titles have a version we haven't synced?
 * Only those are touched. This is what finds saves other consoles uploaded. */
int app_sync_hub_changes(const app_ui *ui, app_summary *sum) {
    ss_transport tr = ss_http_transport(&g_http);
    ss_manifest m;
    size_t i, njobs = 0, cap = 0;
    job_t *jobs = NULL;
    int rc;

    memset(sum, 0, sizeof *sum);
    if (!g_ready || !tr.list_titles) return -1;
    if ((rc = tr.list_titles(tr.user, &m)) != SS_OK) {
        say(ui, "Hub check failed: %s", ss_strerror(rc));
        sum->failed++;
        sum->retry++;
        return 0;
    }
    for (i = 0; i < m.n; i++) {
        const char *key = m.e[i].path, *alias;
        uint32_t ver = (uint32_t)m.e[i].size;
        uint64_t tid;
        int u;
        if (!parse_key(key, &tid, &alias) || !title_allowed(tid)) continue;
        if (skip_has(key, ver) || local_base_version(key) == ver) continue;
        for (u = 0; u < g_nu; u++)
            if (g_use[u] && !strcmp(g_aliases[u], alias) &&
                add_job_v(&jobs, &njobs, &cap, tid, u, ver) != 0) {
                ss_manifest_free(&m);
                free(jobs);
                return -1;
            }
    }
    ss_manifest_free(&m);
    if (njobs > 0) {
        say(ui, "Hub has newer data for %u save(s).", (unsigned)njobs);
        if (njobs > 1) qsort(jobs, njobs, sizeof *jobs, cmp_job);
        run_jobs(jobs, njobs, ui, sum);
    }
    free(jobs);
    return 0;
}

/* The interactive app and the background module must not touch saves at the
 * same time; the app holds this file while it runs. */
void app_lock_acquire(void) {
    FILE *f;
    ss_mkdirs(APP_ROOT);
    f = fopen(APP_LOCK, "wb");
    if (f) { fputs("app\n", f); fclose(f); }
}
void app_lock_release(void) { unlink(APP_LOCK); }
int app_lock_held(void) { return ss_file_exists(APP_LOCK); }

/* ---- the interactive app's entry point ---------------------------------- */
int app_run(const char *config_path, const app_ui *ui, app_summary *sum) {
    memset(sum, 0, sizeof *sum);
    if (app_init(config_path, ui) != 0) return -1;
    return app_sync_all(ui, sum);
}

/* ---- for the settings screens (independent of the saved config) ---------- */
int app_list_profiles(char (*nicks)[40], int max) {
    con_user users[ACC_USER_LIST_SIZE];
    int i, n = list_users(users, ACC_USER_LIST_SIZE);
    if (n < 0) return -1;
    if (n > max) n = max;
    for (i = 0; i < n; i++) snprintf(nicks[i], 40, "%.39s", users[i].nick);
    return n;
}

static int cmp_game(const void *x, const void *y) {
    const char *a = ((const app_game *)x)->name, *b = ((const app_game *)y)->name;
    for (; *a && *b; a++, b++) {
        int ca = tolower((unsigned char)*a), cb = tolower((unsigned char)*b);
        if (ca != cb) return ca - cb;
    }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

int app_list_games(app_game *out, int max, unsigned *err) {
    FsSaveDataInfoReader rd;
    FsSaveDataInfo buf[32];
    Result rc;
    int n = 0, i;

    rc = fsOpenSaveDataInfoReader(&rd, FsSaveDataSpaceId_User);
    if (R_FAILED(rc)) { if (err) *err = (unsigned)rc; return -1; }
    for (;;) {
        s64 total = 0, k;
        if (R_FAILED(fsSaveDataInfoReaderRead(&rd, buf, 32, &total)) || total <= 0) break;
        for (k = 0; k < total; k++) {
            uint64_t tid = buf[k].application_id;
            int dup = 0;
            if (buf[k].save_data_type != FsSaveDataType_Account || tid == 0) continue;
            for (i = 0; i < n; i++) if (out[i].tid == tid) { dup = 1; break; }
            if (dup || n >= max) continue;
            out[n].tid = tid;
            out[n].name[0] = 0;
            n++;
        }
    }
    fsSaveDataInfoReaderClose(&rd);
#ifndef SS_NO_NS
    g_ctl = (NsApplicationControlData *)malloc(sizeof *g_ctl); /* NULL is fine: hex names */
#endif
    for (i = 0; i < n; i++) title_name(out[i].tid, out[i].name, sizeof out[i].name);
#ifndef SS_NO_NS
    free(g_ctl);
    g_ctl = NULL;
#endif
    if (n > 1) qsort(out, (size_t)n, sizeof *out, cmp_game);
    return n;
}

int app_test_connection(const char *host, const char *port, const char *token, char *msg, size_t n) {
    ss_http_cfg c;
    ss_transport tr;
    ss_manifest m;
    int rc;

    memset(&c, 0, sizeof c);
    snprintf(c.host, sizeof c.host, "%s", host);
    snprintf(c.port, sizeof c.port, "%s", port);
    snprintf(c.token, sizeof c.token, "%s", token);
    tr = ss_http_transport(&c);
    rc = tr.list_titles(tr.user, &m);
    if (rc == SS_OK) {
        snprintf(msg, n, "Connected. The hub has %u title(s).", (unsigned)m.n);
        ss_manifest_free(&m);
        return 0;
    }
    switch (rc) {
    case SS_ERR_NET: snprintf(msg, n, "Can't reach %s:%s. Is the hub running, on the same network, and not firewalled?", host, port); break;
    case SS_ERR_AUTH: snprintf(msg, n, "The hub answered but rejected the token. Check it matches the hub's."); break;
    case SS_ERR_PROTO: snprintf(msg, n, "Something answered at %s:%s, but it doesn't look like a SaveSync hub.", host, port); break;
    default: snprintf(msg, n, "Connection failed: %s", ss_strerror(rc)); break;
    }
    return -1;
}
