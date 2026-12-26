/* savesync-eden: sync Eden's save folders with a SaveSync hub.
 *   savesync-eden [-c config] sync | watch | list
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <time.h>
#include <unistd.h>

#include "eden.h"
#include "prefs.h"
#include "savesync.h"

#define MAX_SKIP 128

static prefs_t g_cfg;
static ss_http_cfg g_http;
static char g_data_override[EDEN_PATH], g_process[64], g_state[EDEN_PATH / 2];
static eden_dirs g_dirs;
static eden_user g_users[EDEN_MAX_USERS];
static char g_alias[EDEN_MAX_USERS][48];
static int g_use[EDEN_MAX_USERS], g_nu;
/* conflicts left alone in watch mode: don't retry until the hub moves again */
static struct { char key[80]; uint32_t ver; } g_skip[MAX_SKIP];
static int g_nskip;
static int g_retry; /* the last pass had a failure worth another full pass (not a mere conflict) */

typedef struct { const eden_save *save; ss_manifest before; char label[160]; int interactive; uint32_t hub_ver; } run_ctx;

/* ---- config: the console format, plus two eden_ keys ------------------- */
static int load_config(const char *path) {
    char *text = NULL, *p, *out, err[160] = "";
    size_t len;
    if (ss_read_file(path, &text, &len) != SS_OK) {
        fprintf(stderr, "Cannot read %s (copy platform_linux/config.example.ini there)\n", path);
        return -1;
    }
    for (p = out = text; *p;) { /* take our keys out before the shared parser sees them */
        size_t n = strcspn(p, "\n"), step = n + (p[n] == '\n');
        char line[EDEN_PATH + 64], key[32], val[EDEN_PATH];
        snprintf(line, sizeof line, "%.*s", (int)n, p);
        val[0] = 0;
        if (sscanf(line, " %31[a-z_] = %1023[^\r]", key, val) >= 1 &&
            (!strcmp(key, "eden_data_dir") || !strcmp(key, "eden_process"))) {
            size_t l = strlen(val);
            while (l && (val[l - 1] == ' ' || val[l - 1] == '\t')) val[--l] = 0;
            if (key[5] == 'd') snprintf(g_data_override, sizeof g_data_override, "%s", val);
            else snprintf(g_process, sizeof g_process, "%.63s", val);
        } else {
            memmove(out, p, step);
            out += step;
        }
        p += step;
    }
    *out = 0;
    if (prefs_parse(text, &g_cfg, 1, err, sizeof err)) {
        fprintf(stderr, "%s\n", err);
        free(text);
        return -1;
    }
    free(text);
    snprintf(g_http.host, sizeof g_http.host, "%s", g_cfg.host);
    snprintf(g_http.port, sizeof g_http.port, "%s", g_cfg.port);
    snprintf(g_http.token, sizeof g_http.token, "%s", g_cfg.token);
    return 0;
}

/* re-read every pass: profiles can be added while watching */
static int load_profiles(void) {
    int u, m;
    if (eden_find_dirs(g_data_override, &g_dirs)) {
        fprintf(stderr, "Eden's data folder was not found. Set eden_data_dir in the config.\n");
        return -1;
    }
    g_nu = eden_list_users(&g_dirs, g_users, EDEN_MAX_USERS);
    if (g_nu <= 0) {
        fprintf(stderr, "No Eden profiles in %s. Start Eden once, then try again.\n", g_dirs.nand);
        return -1;
    }
    for (u = 0; u < g_nu; u++) {
        g_use[u] = g_cfg.nusers == 0;
        prefs_alias_from(g_users[u].nick, g_alias[u], sizeof g_alias[u]);
        for (m = 0; m < g_cfg.nusers; m++)
            if (!strcmp(g_cfg.users[m].nick, g_users[u].nick)) {
                memcpy(g_alias[u], g_cfg.users[m].alias, sizeof g_alias[u]);
                g_use[u] = 1;
            }
        for (m = 0; m < u; m++)
            if (g_use[u] && g_use[m] && !strcmp(g_alias[u], g_alias[m])) {
                fprintf(stderr, "Two Eden profiles share the name \"%s\". Add user= lines to the config.\n", g_alias[u]);
                return -1;
            }
    }
    return 0;
}

static const char *title_name(uint64_t tid) {
    int i;
    for (i = 0; i < g_cfg.ntitles; i++)
        if (g_cfg.titles[i].tid == tid) return g_cfg.titles[i].name;
    return "";
}

/* the save as Eden has it, without Eden's own bookkeeping file */
static int mirror(const char *live, const char *dir) {
    char p[EDEN_PATH + 32];
    ss_rmtree(dir);
    if (ss_copy_tree(live, dir) != SS_OK) return -1;
    snprintf(p, sizeof p, "%s/%s", dir, EDEN_SIZE_FILE);
    unlink(p);
    return 0;
}

static int write_back(void *user, const char *work) {
    run_ctx *c = user;
    ss_manifest now;
    char check[EDEN_PATH];
    int same;
    if (eden_running(g_process)) { printf("  Eden was started: leaving its save alone for now\n"); return SS_ERR_IO; }
    snprintf(check, sizeof check, "%s.check", work);
    if (mirror(c->save->dir, check) || ss_scan_dir(check, &now) != SS_OK) return SS_ERR_IO;
    same = ss_manifest_equal(&now, &c->before);
    ss_manifest_free(&now);
    ss_rmtree(check);
    if (!same) { printf("  the save changed during the sync: not overwriting it\n"); return SS_ERR_IO; }
    return eden_replace_save(work, c->save->dir);
}

static void stamp(int64_t t, char *out, size_t n) {
    time_t tt = (time_t)t;
    struct tm *tm = localtime(&tt);
    if (!t || !tm || !strftime(out, n, "%Y-%m-%d %H:%M", tm)) snprintf(out, n, "unknown");
}

static ss_action on_conflict(void *user, const char *key, ss_manifest *local, ss_manifest *hub) {
    run_ctx *c = user;
    char a[32], b[32], line[16];
    (void)key;
    c->hub_ver = hub->version;
    if (!c->interactive) return SS_NOTHING; /* never decide a conflict unattended */
    stamp(c->before.updated, a, sizeof a); /* the live files' times, not the mirror's */
    stamp(hub->updated, b, sizeof b);
    printf("\nCONFLICT: %s\n  this PC: %zu file(s), changed %s\n  hub:     %zu file(s), from %s at %s\n"
           "[l] keep this PC's  [h] take the hub's  [s] skip: ", c->label, local->n, a, hub->n, hub->device, b);
    fflush(stdout);
    if (!fgets(line, sizeof line, stdin)) return SS_NOTHING;
    return line[0] == 'l' ? SS_PUSH : line[0] == 'h' ? SS_PULL : SS_NOTHING;
}

static void make_key(const eden_save *s, char *key, size_t n) {
    snprintf(key, n, "%016" PRIX64 "_%s", s->tid, g_alias[s->user]);
}

static uint32_t synced_version(const char *key) {
    char p[EDEN_PATH];
    unsigned v = 0;
    FILE *f;
    snprintf(p, sizeof p, "%s/state/%s/state.txt", g_state, key);
    if (!(f = fopen(p, "r"))) return 0;
    if (fscanf(f, "version %u", &v) != 1) v = 0;
    fclose(f);
    return v;
}

static int sync_one(const eden_save *s, int interactive) {
    char key[80], work[EDEN_PATH], state[EDEN_PATH], p[EDEN_PATH + 32];
    ss_transport t = ss_http_transport(&g_http);
    ss_config cfg;
    ss_result r;
    run_ctx c;
    int rc;

    make_key(s, key, sizeof key);
    snprintf(work, sizeof work, "%s/work/%s", g_state, key);
    snprintf(state, sizeof state, "%s/state/%s", g_state, key);
    memset(&c, 0, sizeof c);
    c.save = s;
    c.interactive = interactive;
    snprintf(c.label, sizeof c.label, "%016" PRIX64 " %s [%s]", s->tid, title_name(s->tid), g_users[s->user].nick);

    if (mirror(s->dir, work) || ss_scan_dir(work, &c.before) != SS_OK) {
        printf("%s: could not read the save\n", c.label);
        return SS_ERR_IO;
    }
    { /* newest real modification time, for the conflict prompt */
        ss_manifest live;
        if (ss_scan_dir(s->dir, &live) == SS_OK) { c.before.updated = live.updated; ss_manifest_free(&live); }
    }

    /* An earlier download never finished, so the engine will redo it without a backup.
     * The game may have saved since then: keep a copy first. */
    snprintf(p, sizeof p, "%s/pending", state);
    if (ss_file_exists(p)) {
        snprintf(p, sizeof p, "%s/recovery-%lld", state, (long long)time(NULL));
        if (ss_copy_tree(s->dir, p) != SS_OK) { ss_manifest_free(&c.before); ss_rmtree(work); return SS_ERR_IO; }
        printf("%s: finishing an interrupted download (current save copied to %s)\n", c.label, p);
    }

    memset(&cfg, 0, sizeof cfg);
    cfg.device = g_cfg.device;
    cfg.keep_backups = g_cfg.keep_backups;
    cfg.policy = g_cfg.policy == PREFS_POL_LOCAL ? SS_POLICY_LOCAL_WINS : SS_POLICY_HUB_WINS;
    cfg.user = &c;
    cfg.after_pull = write_back;
    if (g_cfg.policy == PREFS_POL_ASK) cfg.on_conflict = on_conflict;

    rc = ss_sync_title(&t, &cfg, key, work, state, &r);
    ss_manifest_free(&c.before);
    ss_rmtree(work);

    if (rc == SS_ERR_EMPTY) {
        if (synced_version(key)) /* it had data before: say so rather than stay silent */
            printf("%s: save folder is empty, not uploading that. To get the hub's copy back, delete\n"
                   "  %s/state.txt and sync again.\n", c.label, state);
        return SS_OK;
    }
    if (rc == SS_ERR_SKIPPED) {
        printf("%s: conflict left unresolved (run \"savesync-eden sync\" in a terminal)\n", c.label);
        if (g_nskip < MAX_SKIP) {
            snprintf(g_skip[g_nskip].key, sizeof g_skip[0].key, "%s", key);
            g_skip[g_nskip++].ver = c.hub_ver;
        }
    } else if (rc != SS_OK) printf("%s: FAILED: %s\n", c.label, ss_strerror(rc));
    else if (r.action != SS_NOTHING)
        printf("%s: v%u, %zu up, %zu down%s\n", c.label, (unsigned)r.version, r.files_up, r.files_down,
               r.backed_up ? ", old save backed up" : "");
    return rc;
}

static int allowed(uint64_t tid) { return prefs_game_enabled(&g_cfg, tid); }

/* changed_only: just the saves whose hub version differs from what we last synced.
 * Returns the number of saves that did not sync. */
static int pass(int interactive, int changed_only) {
    eden_save *saves;
    size_t n, i, j;
    ss_manifest hub;
    ss_transport t = ss_http_transport(&g_http);
    int bad = 0, rc;

    g_retry = 1;
    if (load_profiles() || eden_list_saves(&g_dirs, g_users, g_use, g_nu, &saves, &n)) return 1;
    ss_manifest_init(&hub);
    if (changed_only && (rc = t.list_titles(t.user, &hub)) != SS_OK) {
        printf("Hub check failed: %s\n", ss_strerror(rc));
        free(saves);
        return 1;
    }
    if (!changed_only) g_nskip = 0;
    g_retry = 0;
    for (i = 0; i < n; i++) {
        char key[80];
        if (eden_running(g_process)) { printf("Eden is running: stopping until it closes.\n"); bad++; g_retry = 1; break; }
        if (!allowed(saves[i].tid)) continue;
        make_key(&saves[i], key, sizeof key);
        if (changed_only) {
            uint32_t ver = 0;
            int skip = 0;
            for (j = 0; j < hub.n; j++) if (!strcmp(hub.e[j].path, key)) ver = (uint32_t)hub.e[j].size;
            for (j = 0; j < (size_t)g_nskip; j++) skip |= g_skip[j].ver == ver && !strcmp(g_skip[j].key, key);
            if (!ver || skip || ver == synced_version(key)) continue;
        }
        rc = sync_one(&saves[i], interactive);
        if (rc != SS_OK) bad++;
        if (rc != SS_OK && rc != SS_ERR_SKIPPED) g_retry = 1;
        if (rc == SS_ERR_NET || rc == SS_ERR_AUTH) break;
    }
    ss_manifest_free(&hub);
    free(saves);
    fflush(stdout);
    return bad;
}

static int list(void) {
    eden_save *saves;
    size_t n, i, j;
    ss_manifest hub;
    ss_transport t = ss_http_transport(&g_http);
    int u, rc;

    if (load_profiles() || eden_list_saves(&g_dirs, g_users, g_use, g_nu, &saves, &n)) return 1;
    printf("Eden data: %s\nSaves:     %s/user/save\n\nProfiles (Eden name -> shared name):\n", g_dirs.data, g_dirs.save);
    for (u = 0; u < g_nu; u++)
        printf("  %s -> %s\n", g_users[u].nick, g_use[u] ? g_alias[u] : "(not synced)");
    ss_manifest_init(&hub);
    if ((rc = t.list_titles(t.user, &hub)) != SS_OK) printf("\nHub: %s\n", ss_strerror(rc));
    printf("\nSaves on this PC:\n");
    for (i = 0; i < n; i++) {
        char key[80];
        unsigned ver = 0;
        make_key(&saves[i], key, sizeof key);
        for (j = 0; j < hub.n; j++) if (!strcmp(hub.e[j].path, key)) ver = (unsigned)hub.e[j].size;
        printf("  %-40s hub v%u%s\n", key, ver, allowed(saves[i].tid) ? "" : "  (excluded)");
    }
    printf("\nOn the hub but with no save here (start the game once, or check the profile name):\n");
    for (j = 0; j < hub.n; j++) {
        char key[80];
        int here = 0;
        for (i = 0; i < n; i++) { make_key(&saves[i], key, sizeof key); here |= !strcmp(hub.e[j].path, key); }
        if (!here) printf("  %s\n", hub.e[j].path);
    }
    ss_manifest_free(&hub);
    free(saves);
    return rc != SS_OK;
}

/* full pass at start and after Eden closes; in between, only what the hub has new */
static void watch(void) {
    int was_running = 0, full = 1;
    time_t last = 0;
    printf("Watching Eden. Ctrl+C to stop.\n");
    for (;;) {
        int running = eden_running(g_process);
        if (running) full = 1;
        else {
            if (was_running) { sleep((unsigned)g_cfg.exit_delay_s); last = 0; }
            if (!eden_running(g_process) &&
                (!last || (g_cfg.interval_min && time(NULL) - last >= g_cfg.interval_min * 60))) {
                pass(0, !full);
                full = g_retry;
                last = time(NULL);
            }
        }
        was_running = running;
        fflush(stdout);
        sleep(2);
    }
}

int main(int argc, char **argv) {
    const char *home = getenv("HOME"), *xdg = getenv("XDG_DATA_HOME"), *xc = getenv("XDG_CONFIG_HOME");
    const char *cmd;
    char config[EDEN_PATH], lock[EDEN_PATH];
    FILE *lf;
    int a = 1, n;

    if (!home) home = "";
    if (xc && xc[0]) snprintf(config, sizeof config, "%s/savesync/eden.ini", xc);
    else snprintf(config, sizeof config, "%s/.config/savesync/eden.ini", home);
    if (argc > 2 && !strcmp(argv[1], "-c")) { snprintf(config, sizeof config, "%s", argv[2]); a = 3; }
    cmd = argc == a + 1 ? argv[a] : "";
    if (strcmp(cmd, "sync") && strcmp(cmd, "watch") && strcmp(cmd, "list")) {
        fprintf(stderr, "usage: savesync-eden [-c config] sync | watch | list\n");
        return 2;
    }
    if (load_config(config)) return 1;
    n = xdg && xdg[0] ? snprintf(g_state, sizeof g_state, "%s/savesync/eden", xdg)
                      : snprintf(g_state, sizeof g_state, "%s/.local/share/savesync/eden", home);
    if (n >= (int)sizeof g_state || ss_mkdirs(g_state) != SS_OK) return 1;

    /* one instance at a time: "sync" while "watch" runs would share work folders */
    snprintf(lock, sizeof lock, "%s/lock", g_state);
    if (!(lf = fopen(lock, "w")) || flock(fileno(lf), LOCK_EX | LOCK_NB)) {
        fprintf(stderr, "savesync-eden is already running (stop the watcher first).\n");
        return 1;
    }
    if (!strcmp(cmd, "list")) return list();
    if (!strcmp(cmd, "watch")) watch(); /* runs until killed */
    if (eden_running(g_process)) { fprintf(stderr, "Close Eden first.\n"); return 1; }
    n = pass(isatty(0), 0);
    printf(n ? "%d save(s) did not sync.\n" : "Done.\n", n);
    return n != 0;
}
