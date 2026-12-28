/* savesync-steam: sync selected Steam (Proton) games with the same hub key their Switch
 * version uses.   savesync-steam [-c config] list | sync | watch
 *
 * Only the files a game's entry names are touched on this PC. Anything else the Switch
 * keeps in that save (Nine Sols: PlayerPrefs) is hidden from the engine and handed back
 * to the hub unchanged on every upload.
 */
#include <ctype.h>
#include <dirent.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "prefs.h"
#include "savesync.h"

#define PATH_LEN 1024
#define FULL_LEN (PATH_LEN + 320)

/* A save is <folder><digits>/<file>, identical in format on Steam and Switch.
 * Add a game only after comparing the real files on both. */
typedef struct { const char *name, *appid; uint64_t tid; const char *dir, *folder, *file, *exe; } game;
static const game GAMES[] = {
    { "Nine Sols", "1809540", 0x0100D810170D0000ULL,
      "pfx/drive_c/users/steamuser/AppData/LocalLow/RedCandleGames/NineSols",
      "saveslot", "flags.sav", "NineSols.exe" },
};
#define NGAMES (sizeof GAMES / sizeof *GAMES)

static prefs_t g_cfg;
static ss_http_cfg g_http;
static char g_profile[48], g_steam[PATH_LEN], g_state[PATH_LEN / 2];

/* ---- hub view limited to the files we sync ----------------------------- */
typedef struct { ss_transport in; const game *g; ss_manifest kept; uint32_t hub_ver; } filter;

static int synced_path(const game *g, const char *p) {
    size_t n = strlen(g->folder);
    if (strncmp(p, g->folder, n) || !isdigit((unsigned char)p[n])) return 0;
    while (isdigit((unsigned char)p[n])) n++;
    return p[n] == '/' && !strcmp(p + n + 1, g->file);
}

static int f_get_manifest(void *u, const char *key, ss_manifest *out) {
    filter *f = u;
    ss_manifest all;
    size_t i;
    int rc;
    ss_manifest_init(&all);
    ss_manifest_free(&f->kept);
    ss_manifest_init(&f->kept);
    if ((rc = f->in.get_manifest(f->in.user, key, &all)) != SS_OK) goto done;
    for (i = 0; i < all.n && rc == SS_OK; i++)
        rc = ss_manifest_add(synced_path(f->g, all.e[i].path) ? out : &f->kept,
                             all.e[i].path, all.e[i].size, all.e[i].hash);
    out->version = f->hub_ver = all.version;
    out->updated = all.updated;
    memcpy(out->device, all.device, sizeof out->device);
done:
    ss_manifest_free(&all);
    return rc;
}

static int f_commit(void *u, const char *key, ss_manifest *m, uint32_t base,
                    const char *device, uint32_t *ver, ss_manifest *out) {
    filter *f = u;
    ss_manifest all;
    size_t i;
    int rc = SS_OK;
    ss_manifest_init(&all);
    for (i = 0; i < m->n && rc == SS_OK; i++) rc = ss_manifest_add(&all, m->e[i].path, m->e[i].size, m->e[i].hash);
    for (i = 0; i < f->kept.n && rc == SS_OK; i++)
        rc = ss_manifest_add(&all, f->kept.e[i].path, f->kept.e[i].size, f->kept.e[i].hash);
    if (rc == SS_OK) rc = f->in.commit(f->in.user, key, &all, base, device, ver, out);
    ss_manifest_free(&all);
    return rc;
}

static int f_put(void *u, const char *h, const char *src, uint64_t size) {
    filter *f = u;
    return f->in.put_blob(f->in.user, h, src, size);
}
static int f_get(void *u, const char *h, const char *dst) {
    filter *f = u;
    return f->in.get_blob(f->in.user, h, dst);
}

/* ---- the PC side ------------------------------------------------------- */
/* does <lib>/steamapps/compatdata/<appid>/<dir> exist? */
static int try_library(const char *lib, const game *g, char *out) {
    struct stat st;
    int n = snprintf(out, PATH_LEN, "%s/steamapps/compatdata/%s/%s", lib, g->appid, g->dir);
    return n < PATH_LEN && stat(out, &st) == 0 && S_ISDIR(st.st_mode);
}

/* the usual Steam installs, plus every library listed in their libraryfolders.vdf */
static int find_save_dir(const game *g, char *out) {
    static const char *roots[] = { ".local/share/Steam", ".steam/steam",
                                   ".var/app/com.valvesoftware.Steam/.local/share/Steam" };
    const char *home = getenv("HOME");
    size_t i;
    if (g_steam[0]) return try_library(g_steam, g, out);
    for (i = 0; i < sizeof roots / sizeof *roots; i++) {
        char root[PATH_LEN], vdf[FULL_LEN], line[PATH_LEN], lib[PATH_LEN];
        FILE *f;
        int found = 0;
        snprintf(root, sizeof root, "%s/%s", home ? home : "", roots[i]);
        if (try_library(root, g, out)) return 1;
        snprintf(vdf, sizeof vdf, "%s/steamapps/libraryfolders.vdf", root);
        if (!(f = fopen(vdf, "r"))) continue;
        while (!found && fgets(line, sizeof line, f))
            if (sscanf(line, " \"path\" \"%1023[^\"]\"", lib) == 1) found = try_library(lib, g, out);
        fclose(f);
        if (found) return 1;
    }
    return 0;
}

static int game_running(const game *g) {
    DIR *d = opendir("/proc");
    struct dirent *de;
    int found = 0;
    if (!d) return 0;
    while (!found && (de = readdir(d))) {
        char p[FULL_LEN], comm[64];
        FILE *f;
        if (!isdigit((unsigned char)de->d_name[0])) continue;
        snprintf(p, sizeof p, "/proc/%s/comm", de->d_name);
        if (!(f = fopen(p, "r"))) continue;
        if (fgets(comm, sizeof comm, f)) {
            comm[strcspn(comm, "\n")] = 0;
            found = !strncmp(comm, g->exe, 15); /* the kernel keeps 15 chars */
        }
        fclose(f);
    }
    closedir(d);
    return found;
}

/* copy this game's save files from one folder tree to another (only those) */
static int copy_saves(const game *g, const char *from, const char *to) {
    DIR *d = opendir(from);
    struct dirent *de;
    int rc = SS_OK;
    if (!d) return SS_ERR_IO;
    while (rc == SS_OK && (de = readdir(d))) {
        char rel[300], src[FULL_LEN], dst[FULL_LEN], dir[FULL_LEN], *data = NULL;
        size_t len = 0;
        snprintf(rel, sizeof rel, "%s/%s", de->d_name, g->file);
        if (!synced_path(g, rel)) continue;
        snprintf(src, sizeof src, "%s/%s", from, rel);
        if (!ss_file_exists(src)) continue;
        snprintf(dir, sizeof dir, "%s/%s", to, de->d_name);
        snprintf(dst, sizeof dst, "%s/%s", to, rel);
        if ((rc = ss_mkdirs(dir)) == SS_OK && (rc = ss_read_file(src, &data, &len)) == SS_OK)
            rc = ss_write_file_atomic(dst, data, len);
        free(data);
    }
    closedir(d);
    return rc;
}

static int snapshot(const game *g, const char *live, const char *dir, ss_manifest *m) {
    ss_rmtree(dir);
    if (ss_mkdirs(dir) != SS_OK || copy_saves(g, live, dir) != SS_OK) return SS_ERR_IO;
    return ss_scan_dir(dir, m);
}

typedef struct { const game *g; const char *live; ss_manifest before; int interactive; } run_ctx;

static int write_back(void *user, const char *work) {
    run_ctx *c = user;
    ss_manifest now;
    char check[FULL_LEN], p[FULL_LEN];
    size_t i;
    int same;
    if (game_running(c->g)) { printf("  the game was started: not touching its save\n"); return SS_ERR_IO; }
    snprintf(check, sizeof check, "%s.check", work);
    if (snapshot(c->g, c->live, check, &now) != SS_OK) return SS_ERR_IO;
    same = ss_manifest_equal(&now, &c->before);
    ss_manifest_free(&now);
    ss_rmtree(check);
    if (!same) { printf("  the save changed during the sync: not overwriting it\n"); return SS_ERR_IO; }
    if (copy_saves(c->g, work, c->live) != SS_OK) return SS_ERR_IO;
    for (i = 0; i < c->before.n; i++) { /* slots deleted elsewhere */
        snprintf(p, sizeof p, "%s/%s", work, c->before.e[i].path);
        if (ss_file_exists(p)) continue;
        snprintf(p, sizeof p, "%s/%s", c->live, c->before.e[i].path);
        if (unlink(p)) return SS_ERR_IO;
    }
    return SS_OK;
}

static ss_action on_conflict(void *user, const char *key, ss_manifest *local, ss_manifest *hub) {
    run_ctx *c = user;
    char when[32] = "unknown", line[16];
    time_t t = (time_t)hub->updated;
    struct tm *tm = localtime(&t);
    (void)key;
    if (!c->interactive) return SS_NOTHING;
    if (tm) strftime(when, sizeof when, "%Y-%m-%d %H:%M", tm);
    printf("\nCONFLICT: %s\n  this PC: %zu file(s)\n  hub:     %zu file(s), from %s at %s\n"
           "[l] keep this PC's  [h] take the hub's  [s] skip: ", c->g->name, local->n, hub->n, hub->device, when);
    fflush(stdout);
    if (!fgets(line, sizeof line, stdin)) return SS_NOTHING;
    return line[0] == 'l' ? SS_PUSH : line[0] == 'h' ? SS_PULL : SS_NOTHING;
}

/* ---- one game ---------------------------------------------------------- */
static void make_key(const game *g, char *key, size_t n) { snprintf(key, n, "%016" PRIX64 "_%s", g->tid, g_profile); }

static int sync_game(const game *g, int interactive) {
    char live[PATH_LEN], key[80], work[PATH_LEN], state[PATH_LEN], p[FULL_LEN];
    ss_transport http = ss_http_transport(&g_http), t;
    ss_manifest titles;
    ss_config cfg;
    ss_result r;
    filter f;
    run_ctx c;
    size_t i;
    int rc, on_hub = 0;

    if (!prefs_game_enabled(&g_cfg, g->tid) || !find_save_dir(g, live)) return SS_OK;
    if (game_running(g)) { printf("%s: running, will not touch it\n", g->name); return SS_ERR_IO; }
    make_key(g, key, sizeof key);

    /* Never create the hub entry from the PC: it would lack the Switch-only files, and the
     * Switch would then delete its own copies. */
    ss_manifest_init(&titles);
    rc = http.list_titles(http.user, &titles);
    for (i = 0; i < titles.n; i++) on_hub |= !strcmp(titles.e[i].path, key);
    ss_manifest_free(&titles);
    if (rc != SS_OK) { printf("%s: %s\n", g->name, ss_strerror(rc)); return rc; }
    if (!on_hub) {
        printf("%s: the hub has no %s yet. Sync it from the Switch first (and check \"profile\").\n", g->name, key);
        return SS_ERR_SKIPPED;
    }

    snprintf(work, sizeof work, "%s/work/%s", g_state, key);
    snprintf(state, sizeof state, "%s/state/%s", g_state, key);
    memset(&c, 0, sizeof c);
    c.g = g;
    c.live = live;
    c.interactive = interactive;
    if (snapshot(g, live, work, &c.before) != SS_OK) { printf("%s: could not read the save\n", g->name); return SS_ERR_IO; }

    snprintf(p, sizeof p, "%s/pending", state); /* interrupted download: keep the current files */
    if (ss_file_exists(p)) {
        snprintf(p, sizeof p, "%s/recovery-%lld", state, (long long)time(NULL));
        if (ss_copy_tree(work, p) != SS_OK) { ss_manifest_free(&c.before); return SS_ERR_IO; }
        printf("%s: finishing an interrupted download (current save copied to %s)\n", g->name, p);
    }

    memset(&f, 0, sizeof f);
    f.in = http;
    f.g = g;
    ss_manifest_init(&f.kept);
    t.user = &f;
    t.get_manifest = f_get_manifest;
    t.commit = f_commit;
    t.put_blob = f_put;
    t.get_blob = f_get;
    t.list_titles = NULL;

    memset(&cfg, 0, sizeof cfg);
    cfg.device = g_cfg.device;
    cfg.keep_backups = g_cfg.keep_backups;
    cfg.policy = g_cfg.policy == PREFS_POL_LOCAL ? SS_POLICY_LOCAL_WINS : SS_POLICY_HUB_WINS;
    cfg.user = &c;
    cfg.after_pull = write_back;
    if (g_cfg.policy == PREFS_POL_ASK) cfg.on_conflict = on_conflict;

    rc = ss_sync_title(&t, &cfg, key, work, state, &r);
    ss_manifest_free(&f.kept);
    ss_manifest_free(&c.before);
    ss_rmtree(work);

    if (rc == SS_ERR_SKIPPED) printf("%s: conflict left unresolved (run \"savesync-steam sync\")\n", g->name);
    else if (rc == SS_ERR_EMPTY) printf("%s: no save files on this PC, not uploading that. To get the hub's copy,\n"
                                        "  delete %s/state.txt and sync again.\n", g->name, state);
    else if (rc != SS_OK) printf("%s: FAILED: %s\n", g->name, ss_strerror(rc));
    else if (r.action != SS_NOTHING)
        printf("%s: v%u, %zu up, %zu down%s\n", g->name, (unsigned)r.version, r.files_up, r.files_down,
               r.backed_up ? ", old save backed up" : "");
    return rc;
}

/* ---- commands ---------------------------------------------------------- */
static int load_config(const char *path) {
    char *text = NULL, *p, *out, err[160] = "";
    size_t len;
    if (ss_read_file(path, &text, &len) != SS_OK) {
        fprintf(stderr, "Cannot read %s (copy platform_linux/steam.example.ini there)\n", path);
        return -1;
    }
    for (p = out = text; *p;) { /* take our keys out before the shared parser sees them */
        size_t n = strcspn(p, "\n"), step = n + (p[n] == '\n');
        char line[PATH_LEN + 64], k[32], v[PATH_LEN];
        snprintf(line, sizeof line, "%.*s", (int)n, p);
        v[0] = 0;
        if (sscanf(line, " %31[a-z_] = %1023[^\r]", k, v) >= 1 && (!strcmp(k, "profile") || !strcmp(k, "steam_dir"))) {
            size_t l = strlen(v);
            while (l && (v[l - 1] == ' ' || v[l - 1] == '\t' || v[l - 1] == '/')) v[--l] = 0;
            if (k[0] == 'p') snprintf(g_profile, sizeof g_profile, "%.47s", v);
            else snprintf(g_steam, sizeof g_steam, "%s", v);
        } else {
            memmove(out, p, step);
            out += step;
        }
        p += step;
    }
    *out = 0;
    if (prefs_parse(text, &g_cfg, 1, err, sizeof err)) { fprintf(stderr, "%s\n", err); free(text); return -1; }
    free(text);
    if (!g_profile[0]) { fprintf(stderr, "Set profile = <your Switch profile's shared name>\n"); return -1; }
    snprintf(g_http.host, sizeof g_http.host, "%s", g_cfg.host);
    snprintf(g_http.port, sizeof g_http.port, "%s", g_cfg.port);
    snprintf(g_http.token, sizeof g_http.token, "%s", g_cfg.token);
    return 0;
}

static int pass(int interactive) {
    size_t i;
    int bad = 0;
    for (i = 0; i < NGAMES; i++) bad += sync_game(&GAMES[i], interactive) != SS_OK;
    fflush(stdout);
    return bad;
}

static void watch(void) {
    int was[NGAMES] = { 0 };
    time_t last;
    size_t i;
    pass(0);
    last = time(NULL);
    for (;;) {
        sleep(2);
        for (i = 0; i < NGAMES; i++) {
            int now = game_running(&GAMES[i]);
            if (was[i] && !now) { sleep((unsigned)g_cfg.exit_delay_s); sync_game(&GAMES[i], 0); }
            was[i] = now;
        }
        if (g_cfg.interval_min && time(NULL) - last >= g_cfg.interval_min * 60) {
            for (i = 0; i < NGAMES; i++)
                if (!was[i]) sync_game(&GAMES[i], 0);
            last = time(NULL);
        }
        fflush(stdout);
    }
}

int main(int argc, char **argv) {
    const char *home = getenv("HOME"), *xdg = getenv("XDG_DATA_HOME"), *xc = getenv("XDG_CONFIG_HOME");
    const char *cmd;
    char config[PATH_LEN], lock[PATH_LEN], key[80], dir[PATH_LEN];
    FILE *lf;
    size_t i;
    int a = 1, n;

    if (!home) home = "";
    if (xc && xc[0]) snprintf(config, sizeof config, "%s/savesync/steam.ini", xc);
    else snprintf(config, sizeof config, "%s/.config/savesync/steam.ini", home);
    if (argc > 2 && !strcmp(argv[1], "-c")) { snprintf(config, sizeof config, "%s", argv[2]); a = 3; }
    cmd = argc == a + 1 ? argv[a] : "";
    if (strcmp(cmd, "sync") && strcmp(cmd, "watch") && strcmp(cmd, "list")) {
        fprintf(stderr, "usage: savesync-steam [-c config] sync | watch | list\n");
        return 2;
    }
    if (load_config(config)) return 1;
    if (!strcmp(cmd, "list")) {
        for (i = 0; i < NGAMES; i++) {
            make_key(&GAMES[i], key, sizeof key);
            printf("%s  [%s]%s\n  %s\n", GAMES[i].name, key,
                   prefs_game_enabled(&g_cfg, GAMES[i].tid) ? "" : " (excluded)",
                   find_save_dir(&GAMES[i], dir) ? dir : "save folder not found");
        }
        return 0;
    }
    n = xdg && xdg[0] ? snprintf(g_state, sizeof g_state, "%s/savesync/steam", xdg)
                      : snprintf(g_state, sizeof g_state, "%s/.local/share/savesync/steam", home);
    if (n >= (int)sizeof g_state || ss_mkdirs(g_state) != SS_OK) return 1;
    snprintf(lock, sizeof lock, "%s/lock", g_state);
    if (!(lf = fopen(lock, "w")) || flock(fileno(lf), LOCK_EX | LOCK_NB)) {
        fprintf(stderr, "savesync-steam is already running (stop the watcher first).\n");
        return 1;
    }
    if (!strcmp(cmd, "watch")) watch(); /* runs until killed */
    n = pass(isatty(0));
    printf(n ? "%d game(s) did not sync.\n" : "Done.\n", n);
    return n != 0;
}
