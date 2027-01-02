/* savesync-steam: sync selected Steam (Proton) games with the same hub key their Switch
 * version uses.   savesync-steam [-c config] list | sync | watch
 *
 * Games are listed in steam-games.ini. Only the files a game's entry names are touched on this PC. Anything else the Switch
 * keeps in that save (Nine Sols: PlayerPrefs) is hidden from the engine and handed back
 * to the hub unchanged on every upload.
 *
 * A game with a "plugin" stores its saves differently on Steam. The plugin converts them, so
 * the hub and the sync engine only ever see the Switch format (see plugins/README.md).
 */
#include <ctype.h>
#include <dirent.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "prefs.h"
#include "savesync.h"

#define PATH_LEN 1024
#define FULL_LEN (PATH_LEN + 320)

#define MAX_GAMES 64
#define MAX_FILES 8
#define PROTON_HOME "pfx/drive_c/users/steamuser"

/* one [section] of the games file */
typedef struct {
    char name[96], appid[16], dir[PATH_LEN / 2], process[64];
    char native[PATH_LEN / 2]; /* native Linux build: save folder below ~/.config */
    char plugin[32];           /* converter for the save format; "" = same on both */
    char file[MAX_FILES][160]; /* patterns: '#' = digits, '*' = any run without '/' */
    int nfiles, depth;         /* depth = most '/' in any pattern */
    uint64_t tid;
} game;
static game g_games[MAX_GAMES];
static size_t g_ngames;

/* used when there is no games file, so an existing setup keeps working */
static const char DEFAULT_GAMES[] =
    "[Nine Sols]\n"
    "appid = 1809540\n"
    "switch = 0100D810170D0000\n"
    "path = AppData/LocalLow/RedCandleGames/NineSols\n"
    "file = saveslot#/flags.sav\n"
    "process = NineSols.exe\n"
    "[Hades II]\n"
    "appid = 1145350\n"
    "switch = 0100A00019DE0000\n"
    "path = Saved Games/Hades II\n"
    "file = Profile#.sav\n"
    "file = Profile#.v.sav\n"
    "file = Profile#_Temp.sav\n"
    "process = Hades2.exe\n"
    "[Hollow Knight Silksong]\n"
    "appid = 1030300\n"
    "switch = 010013C00E930000\n"
    "path = AppData/LocalLow/Team Cherry/Hollow Knight Silksong/#\n"
    "native = unity3d/Team Cherry/Hollow Knight Silksong/#\n"
    "file = user#.dat\n"
    "file = Restore_Points#/*.dat\n"
    "process = Hollow Knight Silksong\n"
    "plugin = silksong\n";

static prefs_t g_cfg;
static ss_http_cfg g_http;
static char g_profile[48], g_steam[PATH_LEN], g_state[PATH_LEN / 2], g_confdir[PATH_LEN / 2];

/* ---- hub view limited to the files we sync ----------------------------- */
typedef struct { ss_transport in; const game *g; ss_manifest kept; int no_match; } filter;

static int match(const char *pat, const char *s) {
    if (!*pat) return !*s;
    if (*pat == '#') {
        while (isdigit((unsigned char)*s))
            if (match(pat + 1, ++s)) return 1;
        return 0;
    }
    if (*pat == '*') {
        for (;; s++) {
            if (match(pat + 1, s)) return 1;
            if (!*s || *s == '/') return 0;
        }
    }
    return *pat == *s && match(pat + 1, s + 1);
}

static int synced_path(const game *g, const char *p) {
    int i;
    for (i = 0; i < g->nfiles; i++)
        if (match(g->file[i], p)) return 1;
    return 0;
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
    out->version = all.version;
    out->updated = all.updated;
    memcpy(out->device, all.device, sizeof out->device);
    /* wrong patterns for this game: stop rather than add files the Switch doesn't know */
    if (rc == SS_OK && all.n && !out->n) { f->no_match = 1; rc = SS_ERR_ARG; }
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
typedef struct { const game *g; char *out; time_t newest; int found; } search;

/* newest modification time among this game's save files */
static time_t newest_save(const game *g, const char *root, const char *rel, int depth) {
    char path[FULL_LEN], sub[400];
    time_t best = 0, t;
    struct dirent *de;
    struct stat st;
    DIR *d;
    snprintf(path, sizeof path, "%s%s%s", root, *rel ? "/" : "", rel);
    if (!(d = opendir(path))) return 0;
    while ((de = readdir(d))) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        if (snprintf(sub, sizeof sub, "%s%s%s", rel, *rel ? "/" : "", de->d_name) >= (int)sizeof sub ||
            snprintf(path, sizeof path, "%s/%s", root, sub) >= (int)sizeof path || stat(path, &st)) continue;
        t = 0;
        if (S_ISDIR(st.st_mode)) { if (depth < g->depth) t = newest_save(g, root, sub, depth + 1); }
        else if (synced_path(g, sub)) t = st.st_mtime;
        if (t > best) best = t;
    }
    closedir(d);
    return best;
}

static void consider(search *s, const char *dir) {
    struct stat st;
    time_t t;
    if (strlen(dir) >= PATH_LEN || stat(dir, &st) || !S_ISDIR(st.st_mode)) return;
    t = newest_save(s->g, dir, "", 0);
    if (!s->found || t > s->newest) {
        snprintf(s->out, PATH_LEN, "%s", dir);
        s->newest = t;
        s->found = 1;
    }
}

/* <base>/<rel>; a final "/#" in rel means any all-digit folder (a Steam user ID) */
static void candidate(search *s, const char *base, const char *rel) {
    char dir[FULL_LEN], sub[FULL_LEN];
    size_t n;
    struct dirent *de;
    DIR *d;
    if (snprintf(dir, sizeof dir, "%s/%s", base, rel) >= (int)sizeof dir) return;
    n = strlen(dir);
    if (n < 2 || strcmp(dir + n - 2, "/#")) { consider(s, dir); return; }
    dir[n - 2] = 0;
    if (!(d = opendir(dir))) return;
    while ((de = readdir(d)))
        if (strspn(de->d_name, "0123456789") == strlen(de->d_name) &&
            snprintf(sub, sizeof sub, "%s/%s", dir, de->d_name) < (int)sizeof sub) consider(s, sub);
    closedir(d);
}

/* does <lib>/steamapps/compatdata/<appid>/.../<path> exist? */
static void try_library(search *s, const char *lib) {
    char base[FULL_LEN];
    if (snprintf(base, sizeof base, "%s/steamapps/compatdata/%s/" PROTON_HOME, lib, s->g->appid) < (int)sizeof base)
        candidate(s, base, s->g->dir);
}

/* The native build's folder, and the Proton folder in the usual Steam installs plus every
 * library listed in their libraryfolders.vdf. With several, the one saved to last wins. */
static int find_save_dir(const game *g, char *out) {
    static const char *roots[] = { ".local/share/Steam", ".steam/steam",
                                   ".var/app/com.valvesoftware.Steam/.local/share/Steam" };
    const char *home = getenv("HOME"), *xc = getenv("XDG_CONFIG_HOME");
    search s = { g, out, 0, 0 };
    size_t i;
    if (!home) home = "";
    if (g->native[0]) {
        char base[PATH_LEN];
        if (xc && xc[0]) snprintf(base, sizeof base, "%s", xc);
        else snprintf(base, sizeof base, "%s/.config", home);
        candidate(&s, base, g->native);
        snprintf(base, sizeof base, "%s/.var/app/com.valvesoftware.Steam/config", home);
        candidate(&s, base, g->native);
    }
    if (g_steam[0]) { try_library(&s, g_steam); return s.found; }
    for (i = 0; i < sizeof roots / sizeof *roots; i++) {
        char root[PATH_LEN], vdf[FULL_LEN], line[PATH_LEN], lib[PATH_LEN];
        FILE *f;
        snprintf(root, sizeof root, "%s/%s", home, roots[i]);
        try_library(&s, root);
        snprintf(vdf, sizeof vdf, "%s/steamapps/libraryfolders.vdf", root);
        if (!(f = fopen(vdf, "r"))) continue;
        while (fgets(line, sizeof line, f))
            if (sscanf(line, " \"path\" \"%1023[^\"]\"", lib) == 1) try_library(&s, lib);
        fclose(f);
    }
    return s.found;
}

/* is arg's last path component the game's program, with or without ".exe"? */
static int names_game(const char *arg, const char *process) {
    const char *base = arg, *p;
    size_t n = strlen(process);
    for (p = arg; *p; p++)
        if (*p == '/' || *p == '\\') base = p + 1;
    return !strncmp(base, process, n) && (!base[n] || !strcmp(base + n, ".exe"));
}

static int game_running(const game *g) {
    DIR *d = opendir("/proc");
    struct dirent *de;
    int found = 0;
    if (!d) return 0;
    while (!found && (de = readdir(d))) {
        char p[FULL_LEN], comm[64], cmd[4096];
        size_t n, i;
        FILE *f;
        if (!isdigit((unsigned char)de->d_name[0])) continue;
        snprintf(p, sizeof p, "/proc/%s/comm", de->d_name);
        if (!(f = fopen(p, "r"))) continue;
        if (fgets(comm, sizeof comm, f)) {
            comm[strcspn(comm, "\n")] = 0;
            found = !strncmp(comm, g->process, 15); /* the kernel keeps 15 chars */
        }
        fclose(f);
        snprintf(p, sizeof p, "/proc/%s/cmdline", de->d_name);
        if (found || !(f = fopen(p, "r"))) continue;
        n = fread(cmd, 1, sizeof cmd - 1, f);
        fclose(f);
        cmd[n] = 0;
        for (i = 0; i < n && !found; i += strlen(cmd + i) + 1) found = names_game(cmd + i, g->process);
    }
    closedir(d);
    return found;
}

/* copy this game's save files from one folder tree to another (only those) */
static int copy_saves(const game *g, const char *from, const char *to, const char *rel, int depth) {
    char path[FULL_LEN];
    DIR *d;
    struct dirent *de;
    int rc = SS_OK;
    snprintf(path, sizeof path, "%s%s%s", from, *rel ? "/" : "", rel);
    if (!(d = opendir(path))) return SS_ERR_IO;
    while (rc == SS_OK && (de = readdir(d))) {
        char sub[400], src[FULL_LEN], dst[FULL_LEN], *data = NULL, *slash;
        struct stat st;
        size_t len = 0;
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        if (snprintf(sub, sizeof sub, "%s%s%s", rel, *rel ? "/" : "", de->d_name) >= (int)sizeof sub ||
            snprintf(src, sizeof src, "%s/%s", from, sub) >= (int)sizeof src ||
            snprintf(dst, sizeof dst, "%s/%s", to, sub) >= (int)sizeof dst) continue;
        if (stat(src, &st)) continue;
        if (S_ISDIR(st.st_mode)) {
            if (depth < g->depth) rc = copy_saves(g, from, to, sub, depth + 1);
        } else if (synced_path(g, sub) && (slash = strrchr(dst, '/'))) {
            *slash = 0;
            rc = ss_mkdirs(dst);
            *slash = '/';
            if (rc == SS_OK && (rc = ss_read_file(src, &data, &len)) == SS_OK)
                rc = ss_write_file_atomic(dst, data, len);
            free(data);
        }
    }
    closedir(d);
    return rc;
}

static int snapshot(const game *g, const char *live, const char *dir, ss_manifest *m) {
    ss_rmtree(dir);
    if (ss_mkdirs(dir) != SS_OK || copy_saves(g, live, dir, "", 0) != SS_OK) return SS_ERR_IO;
    return ss_scan_dir(dir, m);
}

/* ---- plugins ----------------------------------------------------------- */
/* <config dir>/plugins, <program dir>/plugins, then <prefix>/lib/savesync/plugins */
static int find_plugin(const char *name, char *out, size_t n) {
    static const char *rel[] = { "plugins", "../lib/savesync/plugins" };
    char self[PATH_LEN], *slash;
    ssize_t len;
    size_t i;
    if (snprintf(out, n, "%splugins/%s", g_confdir, name) < (int)n && access(out, X_OK) == 0) return 1;
    if ((len = readlink("/proc/self/exe", self, sizeof self - 1)) <= 0) return 0;
    self[len] = 0;
    if (!(slash = strrchr(self, '/'))) return 0;
    *slash = 0;
    for (i = 0; i < sizeof rel / sizeof *rel; i++)
        if (snprintf(out, n, "%s/%s/%s", self, rel[i], name) < (int)n && access(out, X_OK) == 0) return 1;
    return 0;
}

static int run_plugin(char **argv) {
    pid_t pid;
    int st;
    fflush(stdout);
    if ((pid = fork()) < 0) return SS_ERR_IO;
    if (!pid) {
        execv(argv[0], argv);
        _exit(127);
    }
    if (waitpid(pid, &st, 0) != pid || !WIFEXITED(st) || WEXITSTATUS(st)) return SS_ERR_IO;
    return SS_OK;
}

static int same_file(const char *a, const char *b) {
    char x[SS_HASH_HEX], y[SS_HASH_HEX];
    uint64_t n, m;
    return ss_sha256_file(a, x, &n) == SS_OK && ss_sha256_file(b, y, &m) == SS_OK && !strcmp(x, y);
}

/* "dir/rel", creating the folders above it */
static int place(char *out, size_t n, const char *dir, const char *rel) {
    char *slash;
    int rc;
    if (snprintf(out, n, "%s/%s", dir, rel) >= (int)n) return SS_ERR_ARG;
    slash = strrchr(out, '/');
    *slash = 0;
    rc = ss_mkdirs(out);
    *slash = '/';
    return rc;
}

/* The Switch's own saves from the hub, so the plugin can match the game version there. */
static int fetch_refs(ss_transport *t, const char *key, const char *dir, char (*refs)[FULL_LEN], int max) {
    ss_manifest m;
    size_t i;
    int n = 0;
    ss_manifest_init(&m);
    ss_rmtree(dir);
    if (ss_mkdirs(dir) != SS_OK || t->get_manifest(t->user, key, &m) != SS_OK) n = -1;
    for (i = 0; n >= 0 && n < max && i < m.n; i++) {
        if (!match("user#.dat", m.e[i].path)) continue;
        if (snprintf(refs[n], FULL_LEN, "%s/%s", dir, m.e[i].path) >= FULL_LEN) { n = -1; break; }
        n = t->get_blob(t->user, m.e[i].hash, refs[n]) == SS_OK ? n + 1 : -1;
    }
    ss_manifest_free(&m);
    return n;
}

#define MAX_REFS 8

/* Switch-format copy of the PC files in `pc`. A file that has not changed since the last sync
 * gets exactly the bytes that were synced, so a plugin that adjusts uploads (or a newer
 * version of it) never makes an untouched save look edited. */
static int convert_out(const game *g, const char *plugin, const char *key, const char *pc,
                       const ss_manifest *files, const char *state, const char *work) {
    static char refs[MAX_REFS][FULL_LEN];
    char dir[FULL_LEN], src[FULL_LEN], dst[FULL_LEN], oldpc[FULL_LEN], oldsw[FULL_LEN];
    ss_transport http = ss_http_transport(&g_http);
    size_t i;
    int nref = -1, j, rc = SS_OK;
    snprintf(dir, sizeof dir, "%s.refs", work);
    ss_rmtree(work);
    if (ss_mkdirs(work) != SS_OK) return SS_ERR_IO;
    for (i = 0; i < files->n && rc == SS_OK; i++) {
        const char *rel = files->e[i].path;
        char *argv[6 + MAX_REFS];
        snprintf(src, sizeof src, "%s/%s", pc, rel);
        snprintf(oldpc, sizeof oldpc, "%s/cache/pc/%s", state, rel);
        snprintf(oldsw, sizeof oldsw, "%s/cache/sw/%s", state, rel);
        if ((rc = place(dst, sizeof dst, work, rel)) != SS_OK) break;
        if (ss_file_exists(oldsw) && same_file(src, oldpc)) { rc = ss_copy_file(oldsw, dst); continue; }
        if (nref < 0 && (nref = fetch_refs(&http, key, dir, refs, MAX_REFS)) < 0) { rc = SS_ERR_NET; break; }
        argv[0] = (char *)plugin;
        argv[1] = "to-switch";
        argv[2] = (char *)rel;
        argv[3] = src;
        argv[4] = dst;
        for (j = 0; j < nref; j++) argv[5 + j] = refs[j];
        argv[5 + nref] = NULL;
        if ((rc = run_plugin(argv)) != SS_OK)
            printf("%s: plugin \"%s\" could not convert %s\n", g->name, g->plugin, rel);
    }
    ss_rmtree(dir);
    return rc;
}

/* PC-format copy of the Switch files in `work`, all converted before anything live changes */
static int convert_back(const game *g, const char *plugin, const char *work, const ss_manifest *sent,
                        const char *pc, const char *stage) {
    ss_manifest m, *old = (ss_manifest *)sent;
    char src[FULL_LEN], dst[FULL_LEN], orig[FULL_LEN];
    size_t i;
    int rc;
    ss_rmtree(stage);
    if (ss_mkdirs(stage) != SS_OK || ss_scan_dir(work, &m) != SS_OK) return SS_ERR_IO;
    for (i = 0, rc = SS_OK; i < m.n && rc == SS_OK; i++) {
        const char *rel = m.e[i].path;
        const ss_entry *was = ss_manifest_find(old, rel);
        snprintf(src, sizeof src, "%s/%s", work, rel);
        snprintf(orig, sizeof orig, "%s/%s", pc, rel);
        if ((rc = place(dst, sizeof dst, stage, rel)) != SS_OK) break;
        if (was && !strcmp(was->hash, m.e[i].hash)) { rc = ss_copy_file(orig, dst); continue; }
        {
            char *argv[] = { (char *)plugin, "to-pc", (char *)rel, src, dst, NULL };
            if ((rc = run_plugin(argv)) != SS_OK)
                printf("%s: plugin \"%s\" could not convert %s\n", g->name, g->plugin, rel);
        }
    }
    ss_manifest_free(&m);
    return rc;
}

/* The engine's backups hold the Switch format. Keep the PC's own files too. */
static int backup_pc(const char *state, const char *pc) {
    char root[FULL_LEN], dir[FULL_LEN];
    int keep = g_cfg.keep_backups > 0 ? g_cfg.keep_backups : 3, n, i;
    struct dirent **list;
    long long id = (long long)time(NULL);
    snprintf(root, sizeof root, "%s/pc-backups", state);
    if (ss_mkdirs(root) != SS_OK) return SS_ERR_IO;
    while (snprintf(dir, sizeof dir, "%s/%lld", root, id) < (int)sizeof dir && access(dir, F_OK) == 0) id++;
    if (ss_copy_tree(pc, dir) != SS_OK) return SS_ERR_IO;
    if ((n = scandir(root, &list, NULL, alphasort)) < 0) return SS_OK;
    for (i = n - 1; i >= 0; i--) { /* newest first; "." and ".." sort before the numbers */
        if (list[i]->d_name[0] != '.' && keep-- <= 0 &&
            snprintf(dir, sizeof dir, "%s/%s", root, list[i]->d_name) < (int)sizeof dir) ss_rmtree(dir);
        free(list[i]);
    }
    free(list);
    return SS_OK;
}

/* remember which PC bytes correspond to which synced bytes */
static void save_cache(const char *state, const char *work, const char *pc) {
    char dir[FULL_LEN], sw[FULL_LEN + 4], old[FULL_LEN + 4];
    snprintf(dir, sizeof dir, "%s/cache", state);
    ss_rmtree(dir);
    if (ss_mkdirs(dir) != SS_OK) return;
    snprintf(sw, sizeof sw, "%s/sw", dir);
    snprintf(old, sizeof old, "%s/pc", dir);
    if (rename(work, sw) || rename(pc, old)) ss_rmtree(dir);
}

typedef struct {
    const game *g;
    const char *live, *state, *pc, *plugin; /* pc, plugin: only for converted games */
    ss_manifest before, sent;               /* PC files as found; their Switch format */
    int interactive;
} run_ctx;

static int write_back(void *user, const char *work) {
    run_ctx *c = user;
    ss_manifest now;
    char check[FULL_LEN], stage[FULL_LEN], p[FULL_LEN];
    const char *from = work;
    size_t i;
    int same;
    if (game_running(c->g)) { printf("  the game was started: not touching its save\n"); return SS_ERR_IO; }
    if (c->plugin) {
        snprintf(stage, sizeof stage, "%s.stage", work);
        if (convert_back(c->g, c->plugin, work, &c->sent, c->pc, stage) != SS_OK) return SS_ERR_IO;
        from = stage;
    }
    snprintf(check, sizeof check, "%s.check", work);
    if (snapshot(c->g, c->live, check, &now) != SS_OK) return SS_ERR_IO;
    same = ss_manifest_equal(&now, &c->before);
    ss_manifest_free(&now);
    ss_rmtree(check);
    if (!same) { printf("  the save changed during the sync: not overwriting it\n"); return SS_ERR_IO; }
    if (c->plugin && c->before.n && backup_pc(c->state, c->pc) != SS_OK) return SS_ERR_IO;
    if (copy_saves(c->g, from, c->live, "", 0) != SS_OK) return SS_ERR_IO;
    for (i = 0; i < c->before.n; i++) { /* files deleted elsewhere */
        if (snprintf(p, sizeof p, "%s/%s", from, c->before.e[i].path) >= (int)sizeof p) return SS_ERR_IO;
        if (ss_file_exists(p)) continue;
        snprintf(p, sizeof p, "%s/%s", c->live, c->before.e[i].path);
        if (unlink(p)) return SS_ERR_IO;
    }
    if (c->plugin) { /* the PC files are now the staged ones */
        ss_rmtree(c->pc);
        if (rename(stage, c->pc)) return SS_ERR_IO;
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
/* The last synced state describes one set of patterns. If they change, forget it, so the
 * two sides are compared afresh (and you are asked) instead of one looking "deleted". */
static int check_patterns(const game *g, const char *state) {
    char p[FULL_LEN], now[MAX_FILES * 161 + 48], *old = NULL;
    size_t len = 0, n = 0;
    int i, rc = SS_OK;
    for (i = 0; i < g->nfiles; i++) n += (size_t)snprintf(now + n, sizeof now - n, "%s\n", g->file[i]);
    if (g->plugin[0]) n += (size_t)snprintf(now + n, sizeof now - n, "plugin %s\n", g->plugin);
    snprintf(p, sizeof p, "%s/patterns", state);
    if (ss_file_exists(p)) {
        if (ss_read_file(p, &old, &len) != SS_OK) return SS_ERR_IO;
        if (strcmp(old, now)) {
            char s[FULL_LEN];
            snprintf(s, sizeof s, "%s/state.txt", state);
            if (unlink(s) && ss_file_exists(s)) rc = SS_ERR_IO;
            else printf("%s: file patterns changed, comparing both sides again\n", g->name);
        }
        free(old);
    }
    if (rc == SS_OK && (rc = ss_mkdirs(state)) == SS_OK) rc = ss_write_file_atomic(p, now, n);
    return rc;
}

static void make_key(const game *g, char *key, size_t n) { snprintf(key, n, "%016" PRIX64 "_%s", g->tid, g_profile); }

static int sync_game(const game *g, int interactive) {
    char live[PATH_LEN], key[80], work[PATH_LEN], state[PATH_LEN], p[FULL_LEN], pc[PATH_LEN + 8], plugin[FULL_LEN];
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
    if (g->plugin[0] && !find_plugin(g->plugin, plugin, sizeof plugin)) {
        printf("%s: plugin \"%s\" is not installed\n", g->name, g->plugin);
        return SS_ERR_IO;
    }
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
    if (check_patterns(g, state) != SS_OK) return SS_ERR_IO;
    memset(&c, 0, sizeof c);
    c.g = g;
    c.live = live;
    c.state = state;
    c.interactive = interactive;
    snprintf(pc, sizeof pc, "%s.pc", work);
    if (g->plugin[0]) {
        c.pc = pc;
        c.plugin = plugin;
    }
    if (snapshot(g, live, c.plugin ? pc : work, &c.before) != SS_OK) { printf("%s: could not read the save\n", g->name); return SS_ERR_IO; }
    if (c.plugin && (convert_out(g, plugin, key, pc, &c.before, state, work) != SS_OK ||
                     ss_scan_dir(work, &c.sent) != SS_OK)) {
        printf("%s: not synced; nothing was changed\n", g->name);
        ss_manifest_free(&c.before);
        ss_rmtree(work);
        ss_rmtree(pc);
        return SS_ERR_IO;
    }

    snprintf(p, sizeof p, "%s/pending", state); /* interrupted download: keep the current files */
    if (ss_file_exists(p)) {
        snprintf(p, sizeof p, "%s/recovery-%lld", state, (long long)time(NULL));
        if (ss_copy_tree(c.plugin ? pc : work, p) != SS_OK) { ss_manifest_free(&c.before); ss_manifest_free(&c.sent); return SS_ERR_IO; }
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
    ss_manifest_free(&c.sent);
    if (rc == SS_OK && c.plugin) save_cache(state, work, pc);
    ss_rmtree(work);
    ss_rmtree(pc);

    if (f.no_match) printf("%s: none of the \"file\" patterns match the Switch save. Check them with \"savesync-steam list\".\n", g->name);
    else if (rc == SS_ERR_SKIPPED) printf("%s: conflict left unresolved (run \"savesync-steam sync\")\n", g->name);
    else if (rc == SS_ERR_EMPTY) printf("%s: no save files on this PC, not uploading that. To get the hub's copy,\n"
                                        "  delete %s/state.txt and sync again.\n", g->name, state);
    else if (rc != SS_OK) printf("%s: FAILED: %s\n", g->name, ss_strerror(rc));
    else if (r.action != SS_NOTHING)
        printf("%s: v%u, %zu up, %zu down%s\n", g->name, (unsigned)r.version, r.files_up, r.files_down,
               r.backed_up ? ", old save backed up" : "");
    return rc;
}

/* ---- the games file ---------------------------------------------------- */
static char *trim(char *s) {
    char *e;
    while (isspace((unsigned char)*s)) s++;
    for (e = s + strlen(s); e > s && isspace((unsigned char)e[-1]);) *--e = 0;
    return s;
}

static int put(char *dst, size_t n, const char *v) {
    return !*v || snprintf(dst, n, "%s", v) >= (int)n;
}

static int game_key(game *g, const char *k, const char *v) {
    if (!strcmp(k, "appid")) return strspn(v, "0123456789") != strlen(v) || put(g->appid, sizeof g->appid, v);
    if (!strcmp(k, "switch")) {
        if (strlen(v) != 16 || strspn(v, "0123456789abcdefABCDEF") != 16) return 1;
        g->tid = strtoull(v, NULL, 16);
        return 0;
    }
    if (!strcmp(k, "path")) return !ss_valid_path(v) || put(g->dir, sizeof g->dir, v);
    if (!strcmp(k, "native")) return !ss_valid_path(v) || put(g->native, sizeof g->native, v);
    if (!strcmp(k, "plugin")) /* a bare program name: it is run from the plugin folders only */
        return strspn(v, "abcdefghijklmnopqrstuvwxyz0123456789_-") != strlen(v) || put(g->plugin, sizeof g->plugin, v);
    if (!strcmp(k, "process")) return put(g->process, sizeof g->process, v);
    if (!strcmp(k, "file")) {
        const char *p;
        int depth = 0;
        if (g->nfiles == MAX_FILES || !ss_valid_path(v) || put(g->file[g->nfiles], sizeof g->file[0], v)) return 1;
        for (p = v; *p; p++) depth += *p == '/';
        if (depth > g->depth) g->depth = depth;
        g->nfiles++;
        return 0;
    }
    return 1; /* unknown key */
}

static int parse_games(char *text, const char *from) {
    char *line = text, *next;
    int nr = 0;
    size_t i, j;
    game *g = NULL;
    for (; line; line = next) {
        char *s, *eq;
        nr++;
        if ((next = strchr(line, '\n'))) *next++ = 0;
        s = trim(line);
        if (!*s || *s == '#' || *s == ';') continue;
        if (*s == '[') {
            size_t l = strlen(s);
            if (l < 3 || s[l - 1] != ']' || g_ngames == MAX_GAMES) goto bad;
            s[l - 1] = 0;
            g = &g_games[g_ngames++];
            if (put(g->name, sizeof g->name, s + 1)) goto bad;
            continue;
        }
        if (!g || !(eq = strchr(s, '='))) goto bad;
        *eq = 0;
        if (game_key(g, trim(s), trim(eq + 1))) goto bad;
    }
    for (i = 0; i < g_ngames; i++) {
        g = &g_games[i];
        if (!g->appid[0] || !g->tid || !g->dir[0] || !g->process[0] || !g->nfiles) {
            fprintf(stderr, "%s: [%s] needs appid, switch, path, file and process\n", from, g->name);
            return -1;
        }
        for (j = 0; j < i; j++)
            if (g_games[j].tid == g->tid) {
                fprintf(stderr, "%s: two games use the same switch ID\n", from);
                return -1;
            }
    }
    if (!g_ngames) fprintf(stderr, "%s: no games listed\n", from);
    return g_ngames ? 0 : -1;
bad:
    fprintf(stderr, "%s: line %d is not valid\n", from, nr);
    return -1;
}

/* steam-games.ini beside the main config, else the built-in list */
static int load_games(const char *config) {
    char path[FULL_LEN], *text = NULL;
    const char *slash = strrchr(config, '/');
    size_t len = 0;
    int rc;
    snprintf(path, sizeof path, "%.*ssteam-games.ini", slash ? (int)(slash - config + 1) : 0, config);
    if (ss_file_exists(path)) {
        if (ss_read_file(path, &text, &len) != SS_OK) { fprintf(stderr, "Cannot read %s\n", path); return -1; }
    } else {
        if (!(text = malloc(sizeof DEFAULT_GAMES))) return -1;
        memcpy(text, DEFAULT_GAMES, sizeof DEFAULT_GAMES);
    }
    rc = parse_games(text, path);
    free(text);
    return rc;
}

/* what is on each side, to check a new entry before syncing it */
static void list_game(const game *g) {
    char key[80], dir[PATH_LEN], tmp[] = "/tmp/savesync-XXXXXX";
    ss_transport t = ss_http_transport(&g_http);
    ss_manifest m;
    size_t i;
    int rc;
    make_key(g, key, sizeof key);
    printf("%s  [%s]%s\n", g->name, key, prefs_game_enabled(&g_cfg, g->tid) ? "" : " (excluded)");
    if (g->plugin[0]) {
        char plugin[FULL_LEN];
        printf("  Plugin: %s\n", find_plugin(g->plugin, plugin, sizeof plugin) ? plugin : "NOT INSTALLED");
    }
    if (!find_save_dir(g, dir)) printf("  PC: save folder not found\n");
    else {
        printf("  PC: %s\n", dir);
        ss_manifest_init(&m);
        if (mkdtemp(tmp) && snapshot(g, dir, tmp, &m) == SS_OK) {
            for (i = 0; i < m.n; i++) printf("    syncs  %s\n", m.e[i].path);
            if (!m.n) printf("    no file matches\n");
        }
        ss_manifest_free(&m);
        ss_rmtree(tmp);
    }
    ss_manifest_init(&m);
    if ((rc = t.get_manifest(t.user, key, &m)) != SS_OK) printf("  Hub: %s\n", ss_strerror(rc));
    else {
        printf("  Hub: %s\n", m.n ? "" : "nothing yet (sync from the Switch first)");
        for (i = 0; i < m.n; i++) printf("    %s  %s\n", synced_path(g, m.e[i].path) ? "syncs" : "keeps", m.e[i].path);
    }
    ss_manifest_free(&m);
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
    for (i = 0; i < g_ngames; i++) bad += sync_game(&g_games[i], interactive) != SS_OK;
    fflush(stdout);
    return bad;
}

static void watch(void) {
    int was[MAX_GAMES] = { 0 };
    time_t last;
    size_t i;
    pass(0);
    last = time(NULL);
    for (;;) {
        sleep(2);
        for (i = 0; i < g_ngames; i++) {
            int now = game_running(&g_games[i]);
            if (was[i] && !now) { sleep((unsigned)g_cfg.exit_delay_s); sync_game(&g_games[i], 0); }
            was[i] = now;
        }
        if (g_cfg.interval_min && time(NULL) - last >= g_cfg.interval_min * 60) {
            for (i = 0; i < g_ngames; i++)
                if (!was[i]) sync_game(&g_games[i], 0);
            last = time(NULL);
        }
        fflush(stdout);
    }
}

int main(int argc, char **argv) {
    const char *home = getenv("HOME"), *xdg = getenv("XDG_DATA_HOME"), *xc = getenv("XDG_CONFIG_HOME");
    const char *cmd;
    char config[PATH_LEN], lock[PATH_LEN];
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
    {
        const char *slash = strrchr(config, '/');
        snprintf(g_confdir, sizeof g_confdir, "%.*s", slash ? (int)(slash - config + 1) : 0, config);
        if (!slash) snprintf(g_confdir, sizeof g_confdir, "./");
    }
    if (load_config(config) || load_games(config)) return 1;
    if (!strcmp(cmd, "list")) {
        for (i = 0; i < g_ngames; i++) list_game(&g_games[i]);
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
