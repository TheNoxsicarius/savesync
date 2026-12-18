#include "savesync.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#define PATHBUF 1024

/* Length-checked string building: fail with SS_ERR_ARG instead of truncating. */
static int str_copy(char *out, size_t n, const char *s) {
    size_t l = strlen(s);
    if (l + 1 > n) return SS_ERR_ARG;
    memcpy(out, s, l + 1);
    return SS_OK;
}
static int str_join(char *out, size_t n, const char *a, const char *b) {
    size_t la = strlen(a), lb = strlen(b);
    if (la + 1 + lb + 1 > n) return SS_ERR_ARG;
    memcpy(out, a, la);
    out[la] = '/';
    memcpy(out + la + 1, b, lb + 1);
    return SS_OK;
}
static int str_suffix(char *out, size_t n, const char *s, const char *suf) {
    size_t ls = strlen(s), lx = strlen(suf);
    if (ls + lx + 1 > n) return SS_ERR_ARG;
    memcpy(out, s, ls);
    memcpy(out + ls, suf, lx + 1);
    return SS_OK;
}

/* Console devoptab roots look like "save:" / "sdmc:". Normalise "save:/" and
 * "save://" to "save:" so joins give "save:/file", and open a bare "save:"
 * as "save:/". Plain POSIX paths are unaffected. */
static int norm_root(const char *in, char *out, size_t n) {
    size_t len;
    int rc = str_copy(out, n, in);
    if (rc != SS_OK) return rc;
    len = strlen(out);
    while (len > 1 && out[len - 1] == '/') out[--len] = 0;
    return SS_OK;
}

static DIR *open_dir(const char *p) {
    size_t l = strlen(p);
    if (l && p[l - 1] == ':') {
        char b[PATHBUF];
        if (l + 2 > sizeof b) return NULL;
        memcpy(b, p, l);
        b[l] = '/';
        b[l + 1] = 0;
        return opendir(b);
    }
    return opendir(p);
}

int ss_file_exists(const char *path) {
    struct stat st;
    return stat(path, &st) == 0;
}

int ss_mkdirs(const char *path) {
    char buf[PATHBUF];
    size_t i, len = strlen(path);
    if (len == 0 || len >= sizeof buf) return SS_ERR_ARG;
    memcpy(buf, path, len + 1);
    {   /* never try to mkdir the device itself ("sdmc:") */
        const char *colon = strchr(buf, ':');
        const char *slash = strchr(buf, '/');
        i = (colon && (!slash || colon < slash)) ? (size_t)(colon - buf) + 2 : 1;
        if (i > len) return SS_OK;
    }
    for (; i <= len; i++) {
        if (buf[i] == '/' || buf[i] == 0) {
            char c = buf[i];
            buf[i] = 0;
            if (mkdir(buf, 0777) != 0 && errno != EEXIST) return SS_ERR_IO;
            buf[i] = c;
        }
    }
    return SS_OK;
}

int ss_read_file(const char *path, char **out, size_t *len) {
    FILE *f = fopen(path, "rb");
    long sz;
    char *buf;
    if (!f) return SS_ERR_IO;
    if (fseek(f, 0, SEEK_END) != 0 || (sz = ftell(f)) < 0 ||
        fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return SS_ERR_IO;
    }
    buf = (char *)malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return SS_ERR_NOMEM; }
    if (fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        free(buf);
        fclose(f);
        return SS_ERR_IO;
    }
    fclose(f);
    buf[sz] = 0;
    *out = buf;
    if (len) *len = (size_t)sz;
    return SS_OK;
}

static int move_file(const char *tmp, const char *dst) {
    if (rename(tmp, dst) == 0) return SS_OK;
    /* FAT/exFAT refuse rename over an existing file on some stacks */
    if (ss_file_exists(dst)) unlink(dst);
    return rename(tmp, dst) == 0 ? SS_OK : SS_ERR_IO;
}

int ss_write_file_atomic(const char *path, const void *buf, size_t len) {
    char tmp[PATHBUF];
    FILE *f;
    if (str_suffix(tmp, sizeof tmp, path, ".sstmp") != SS_OK) return SS_ERR_ARG;
    f = fopen(tmp, "wb");
    if (!f) return SS_ERR_IO;
    if (len && fwrite(buf, 1, len, f) != len) {
        fclose(f);
        unlink(tmp);
        return SS_ERR_IO;
    }
    if (fflush(f) != 0 || fclose(f) != 0) {
        unlink(tmp);
        return SS_ERR_IO;
    }
    return move_file(tmp, path);
}

int ss_copy_file(const char *src, const char *dst) {
    char tmp[PATHBUF];
    static char buf[16384];
    FILE *in, *out;
    size_t n;
    if (str_suffix(tmp, sizeof tmp, dst, ".sstmp") != SS_OK) return SS_ERR_ARG;
    in = fopen(src, "rb");
    if (!in) return SS_ERR_IO;
    out = fopen(tmp, "wb");
    if (!out) { fclose(in); return SS_ERR_IO; }
    while ((n = fread(buf, 1, sizeof buf, in)) > 0) {
        if (fwrite(buf, 1, n, out) != n) {
            fclose(in); fclose(out); unlink(tmp);
            return SS_ERR_IO;
        }
    }
    if (ferror(in)) { fclose(in); fclose(out); unlink(tmp); return SS_ERR_IO; }
    fclose(in);
    if (fflush(out) != 0 || fclose(out) != 0) { unlink(tmp); return SS_ERR_IO; }
    return move_file(tmp, dst);
}

/* depth-limited recursion keeps stack use bounded on console sysmodules */
#define MAX_DEPTH 16

static int copy_tree_r(const char *src, const char *dst, int depth) {
    DIR *d;
    struct dirent *de;
    int rc = SS_OK;
    if (depth > MAX_DEPTH) return SS_ERR_ARG;
    if ((rc = ss_mkdirs(dst)) != SS_OK) return rc;
    d = open_dir(src);
    if (!d) return SS_ERR_IO;
    while (rc == SS_OK && (de = readdir(d)) != NULL) {
        char s[PATHBUF], t[PATHBUF];
        struct stat st;
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        if (str_join(s, sizeof s, src, de->d_name) != SS_OK ||
            str_join(t, sizeof t, dst, de->d_name) != SS_OK) {
            rc = SS_ERR_ARG;
            break;
        }
        if (stat(s, &st) != 0) { rc = SS_ERR_IO; break; }
        if (S_ISDIR(st.st_mode)) rc = copy_tree_r(s, t, depth + 1);
        else if (S_ISREG(st.st_mode)) rc = ss_copy_file(s, t);
    }
    closedir(d);
    return rc;
}

int ss_copy_tree(const char *src, const char *dst) {
    char s[PATHBUF], d[PATHBUF];
    if (norm_root(src, s, sizeof s) != SS_OK || norm_root(dst, d, sizeof d) != SS_OK)
        return SS_ERR_ARG;
    return copy_tree_r(s, d, 0);
}

static int rmtree_r(const char *path, int depth) {
    struct stat st;
    DIR *d;
    struct dirent *de;
    int rc = SS_OK;
    if (stat(path, &st) != 0) return SS_OK; /* already gone */
    if (!S_ISDIR(st.st_mode)) return unlink(path) == 0 ? SS_OK : SS_ERR_IO;
    if (depth > MAX_DEPTH) return SS_ERR_ARG;
    d = opendir(path);
    if (!d) return SS_ERR_IO;
    while (rc == SS_OK && (de = readdir(d)) != NULL) {
        char s[PATHBUF];
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        if (str_join(s, sizeof s, path, de->d_name) != SS_OK) {
            rc = SS_ERR_ARG;
            break;
        }
        rc = rmtree_r(s, depth + 1);
    }
    closedir(d);
    if (rc == SS_OK && rmdir(path) != 0) rc = SS_ERR_IO;
    return rc;
}

int ss_rmtree(const char *path) { return rmtree_r(path, 0); }

static int is_sstmp(const char *name) {
    size_t n = strlen(name);
    return n > 6 && strcmp(name + n - 6, ".sstmp") == 0;
}

static int scan_r(const char *root, const char *rel, ss_manifest *m, int depth) {
    char dirpath[PATHBUF];
    DIR *d;
    struct dirent *de;
    int rc = SS_OK;
    if (depth > MAX_DEPTH) return SS_ERR_ARG;
    rc = rel[0] ? str_join(dirpath, sizeof dirpath, root, rel)
                : str_copy(dirpath, sizeof dirpath, root);
    if (rc != SS_OK) return rc; /* was silently truncated before */
    d = open_dir(dirpath);
    if (!d) return SS_ERR_IO;
    while (rc == SS_OK && (de = readdir(d)) != NULL) {
        char r2[PATHBUF], full[PATHBUF];
        struct stat st;
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        rc = rel[0] ? str_join(r2, sizeof r2, rel, de->d_name)
                    : str_copy(r2, sizeof r2, de->d_name);
        if (rc != SS_OK) break;
        if ((rc = str_join(full, sizeof full, root, r2)) != SS_OK) break;
        if (is_sstmp(de->d_name)) continue; /* our own leftover temp files */
        if (stat(full, &st) != 0) { rc = SS_ERR_IO; break; }
        if (S_ISDIR(st.st_mode)) {
            rc = scan_r(root, r2, m, depth + 1);
        } else if (S_ISREG(st.st_mode)) {
            char hash[SS_HASH_HEX];
            uint64_t size;
            if (!ss_valid_path(r2)) { rc = SS_ERR_ARG; break; }
            rc = ss_sha256_file(full, hash, &size);
            if (rc == SS_OK) rc = ss_manifest_add(m, r2, size, hash);
            if (rc == SS_OK && (int64_t)st.st_mtime > m->updated)
                m->updated = (int64_t)st.st_mtime;
        }
    }
    closedir(d);
    return rc;
}

int ss_scan_dir(const char *root, ss_manifest *m) {
    int rc;
    char nroot[PATHBUF];
    ss_manifest_init(m);
    if (norm_root(root, nroot, sizeof nroot) != SS_OK) { ss_manifest_free(m); return SS_ERR_ARG; }
    rc = scan_r(nroot, "", m, 0);
    if (rc != SS_OK) { ss_manifest_free(m); return rc; }
    ss_manifest_sort(m);
    return SS_OK;
}
