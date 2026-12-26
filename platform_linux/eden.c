#include "eden.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "savesync.h"

#define OLD_SUFFIX ".sstmp-old"
#define NEW_SUFFIX ".sstmp-new"

/* length-checked "a/b" or "a+b": fail rather than truncate a path we may write to */
static int join(char *out, const char *a, const char *sep, const char *b) {
    int n = snprintf(out, EDEN_PATH, "%s%s%s", a, sep, b);
    return (n < 0 || n >= EDEN_PATH) ? -1 : 0;
}

static int is_dir(const char *p) {
    struct stat st;
    return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

/* value of `key=` in Eden's qt-config.ini, if it names an existing folder */
static void config_dir(const char *ini, const char *key, char *out) {
    FILE *f = fopen(ini, "r");
    char line[EDEN_PATH + 64];
    size_t kl = strlen(key);
    if (!f) return;
    while (fgets(line, sizeof line, f)) {
        char *v, *d;
        size_t l;
        if (strncmp(line, key, kl) || line[kl] != '=') continue;
        for (v = d = line + kl + 1; *v && *v != '\r' && *v != '\n'; v++)
            if (*v != '"') *d++ = *v;
        *d = 0;
        v = line + kl + 1;
        for (l = strlen(v); l > 1 && v[l - 1] == '/';) v[--l] = 0;
        if (l && l < EDEN_PATH && is_dir(v)) memcpy(out, v, l + 1);
    }
    fclose(f);
}

int eden_find_dirs(const char *override, eden_dirs *d) {
    const char *home = getenv("HOME"), *xdg = getenv("XDG_DATA_HOME"), *xc = getenv("XDG_CONFIG_HOME");
    char ini[EDEN_PATH];
    int n;
    memset(d, 0, sizeof *d);
    if (!home) home = "";
    if (override && override[0]) {
        n = override[0] == '~' ? join(d->data, home, "", override + 1) : join(d->data, override, "", "");
        if (n) return -1;
    } else {
        if (xdg && xdg[0] ? join(d->data, xdg, "/", "eden") : join(d->data, home, "/", ".local/share/eden")) return -1;
        if (!is_dir(d->data) && join(d->data, home, "/", ".var/app/dev.eden_emu.eden/data/eden")) return -1;
    }
    if (!is_dir(d->data) || join(d->nand, d->data, "/", "nand")) return -1;

    /* custom folders set in Eden: portable, then Flatpak, then the normal config location */
    if (join(ini, d->data, "/", "config/qt-config.ini")) return -1;
    if (access(ini, R_OK) && join(ini, d->data, "/", "../../config/eden/qt-config.ini")) return -1;
    if (access(ini, R_OK) && (xc && xc[0] ? join(ini, xc, "/", "eden/qt-config.ini")
                                          : join(ini, home, "/", ".config/eden/qt-config.ini")))
        return -1;
    config_dir(ini, "nand_directory", d->nand);
    memcpy(d->save, d->nand, sizeof d->save);
    config_dir(ini, "save_directory", d->save);
    return 0;
}

/* profiles.dat: 0x10 bytes of padding, then 8 records of 0xC8 bytes:
 * uuid[16], uuid[16], u64 timestamp, char username[32], 128 bytes of extra data */
int eden_list_users(const eden_dirs *d, eden_user *out, int max) {
    char path[EDEN_PATH];
    unsigned char raw[0x650];
    FILE *f;
    int i, k, n = 0;
    if (join(path, d->nand, "/", "system/save/8000000000000010/su/avators/profiles.dat")) return -1;
    if (!(f = fopen(path, "rb"))) return -1;
    if (fread(raw, 1, sizeof raw, f) != sizeof raw) { fclose(f); return -1; }
    fclose(f);
    for (i = 0; i < EDEN_MAX_USERS && n < max; i++) {
        const unsigned char *u = raw + 0x10 + i * 0xC8;
        int any = 0;
        for (k = 0; k < 16; k++) any |= u[k];
        if (!any) continue;
        for (k = 0; k < 16; k++) {
            snprintf(out[n].uid_hex + 2 * k, 3, "%02X", u[15 - k]); /* folder name: reversed */
            snprintf(out[n].uuid_raw + 2 * k, 3, "%02x", u[k]);     /* newer layout: in order */
        }
        memcpy(out[n].nick, u + 0x28, 32);
        out[n].nick[32] = 0;
        n++;
    }
    return n;
}

/* A crash between the two renames leaves "<save>.sstmp-old" and no <save>: put it back. */
static void repair(const char *live) {
    char target[EDEN_PATH], old[EDEN_PATH], fresh[EDEN_PATH];
    ssize_t l = readlink(live, target, sizeof target - 1); /* a save folder may be a symlink */
    if (l > 0) {
        target[l] = 0;
        if (target[0] != '/') {
            char rel[EDEN_PATH];
            const char *slash = strrchr(live, '/');
            memcpy(rel, target, (size_t)l + 1);
            if (!slash || snprintf(target, sizeof target, "%.*s/%s", (int)(slash - live), live, rel) >= EDEN_PATH) return;
        }
        live = target;
    }
    if (join(old, live, "", OLD_SUFFIX) || join(fresh, live, "", NEW_SUFFIX)) return;
    if (is_dir(old)) {
        if (access(live, F_OK)) { if (rename(old, live)) return; }
        else ss_rmtree(old);
    }
    ss_rmtree(fresh);
}

/* 16 hex digits, optionally followed by the suffix of an interrupted swap */
static int title_entry(const char *s, uint64_t *tid) {
    char hex[17];
    int i;
    if (strlen(s) != 16 && !(strlen(s) == 16 + strlen(OLD_SUFFIX) && !strcmp(s + 16, OLD_SUFFIX))) return 0;
    for (i = 0; i < 16; i++) if (!isxdigit((unsigned char)s[i])) return 0;
    memcpy(hex, s, 16);
    hex[16] = 0;
    *tid = strtoull(hex, NULL, 16);
    return 1;
}

static int add_save(eden_save **v, size_t *n, size_t *cap, uint64_t tid, int user, const char *dir, int newer) {
    size_t i;
    for (i = 0; i < *n; i++)
        if ((*v)[i].tid == tid && (*v)[i].user == user) {
            if (newer) memcpy((*v)[i].dir, dir, strlen(dir) + 1); /* Eden prefers the newer layout */
            return 0;
        }
    if (*n == *cap) {
        size_t nc = *cap ? *cap * 2 : 32;
        eden_save *p = realloc(*v, nc * sizeof *p);
        if (!p) return -1;
        *v = p;
        *cap = nc;
    }
    (*v)[*n].tid = tid;
    (*v)[*n].user = user;
    memcpy((*v)[*n].dir, dir, strlen(dir) + 1);
    (*n)++;
    return 0;
}

static int scan_user(const char *root, int user, int newer, eden_save **v, size_t *n, size_t *cap) {
    DIR *d = opendir(root);
    struct dirent *de;
    int rc = 0;
    if (!d) return access(root, F_OK) ? 0 : -1;
    while (!rc && (de = readdir(d))) {
        char name[17], title[EDEN_PATH], dir[EDEN_PATH];
        uint64_t tid;
        if (!title_entry(de->d_name, &tid)) continue;
        memcpy(name, de->d_name, 16);
        name[16] = 0;
        if (join(title, root, "/", name) || join(dir, title, newer ? "/" : "", newer ? "0" : "")) { rc = -1; break; }
        repair(dir);
        if (is_dir(dir)) rc = add_save(v, n, cap, tid, user, dir, newer);
    }
    closedir(d);
    return rc;
}

int eden_list_saves(const eden_dirs *d, const eden_user *users, const int *use, int nu,
                    eden_save **out, size_t *n) {
    size_t cap = 0;
    int u;
    *out = NULL;
    *n = 0;
    for (u = 0; u < nu; u++) {
        char classic[EDEN_PATH], newer[EDEN_PATH];
        if (!use[u]) continue;
        if (snprintf(classic, sizeof classic, "%s/user/save/0000000000000000/%s", d->save, users[u].uid_hex) >= EDEN_PATH ||
            snprintf(newer, sizeof newer, "%s/user/save/account/%s", d->save, users[u].uuid_raw) >= EDEN_PATH ||
            scan_user(classic, u, 0, out, n, &cap) || scan_user(newer, u, 1, out, n, &cap)) {
            free(*out);
            *out = NULL;
            return -1;
        }
    }
    return 0;
}

int eden_running(const char *extra) {
    DIR *d = opendir("/proc");
    struct dirent *de;
    int found = 0;
    if (!d) return 0;
    while (!found && (de = readdir(d))) {
        char p[300], comm[64];
        FILE *f;
        if (!isdigit((unsigned char)de->d_name[0])) continue;
        snprintf(p, sizeof p, "/proc/%s/comm", de->d_name);
        if (!(f = fopen(p, "r"))) continue;
        if (fgets(comm, sizeof comm, f)) {
            comm[strcspn(comm, "\n")] = 0;
            found = !strcmp(comm, "eden") || !strcmp(comm, "eden-cli") ||
                    (extra && extra[0] && !strncmp(comm, extra, 15)); /* the kernel keeps 15 chars */
        }
        fclose(f);
    }
    closedir(d);
    return found;
}

int eden_replace_save(const char *work, const char *live_in) {
    char old[EDEN_PATH], fresh[EDEN_PATH], a[EDEN_PATH], b[EDEN_PATH];
    char *live = realpath(live_in, NULL); /* replace a symlink's target, not the link */
    int rc = SS_ERR_IO;
    if (!live) return SS_ERR_IO;
    if (join(old, live, "", OLD_SUFFIX) || join(fresh, live, "", NEW_SUFFIX) ||
        join(a, live, "/", EDEN_SIZE_FILE) || join(b, fresh, "/", EDEN_SIZE_FILE)) goto done;
    ss_rmtree(fresh);
    ss_rmtree(old);
    if (ss_copy_tree(work, fresh) != SS_OK) goto done;
    if (ss_file_exists(a) && ss_copy_file(a, b) != SS_OK) goto done;
    sync(); /* the new copy must be on disk before it takes the old one's place */
    if (rename(live, old)) goto done;
    if (rename(fresh, live)) { if (rename(old, live)) fprintf(stderr, "save left at %s\n", old); goto done; }
    ss_rmtree(old);
    rc = SS_OK;
done:
    if (rc != SS_OK) ss_rmtree(fresh);
    free(live);
    return rc;
}
