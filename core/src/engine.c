#include "savesync.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define PATHBUF 1024
#define MAX_ROUNDS 5
#define ROUND_AGAIN 100 /* internal: hub moved under us, rescan and decide again */

/* length-checked "a/b": fails instead of truncating */
static int pj(char *out, size_t n, const char *a, const char *b) {
    size_t la = strlen(a), lb = strlen(b);
    if (la + 1 + lb + 1 > n) return SS_ERR_ARG;
    memcpy(out, a, la);
    out[la] = '/';
    memcpy(out + la + 1, b, lb + 1);
    return SS_OK;
}

/* "<dir>/b<id>" for local backups */
static int bpath(char *out, size_t n, const char *dir, unsigned id) {
    char tail[16]; /* "/b4294967295" is 12 chars */
    size_t dl = strlen(dir), tl = (size_t)snprintf(tail, sizeof tail, "/b%u", id);
    if (dl + tl + 1 > n) return SS_ERR_ARG;
    memcpy(out, dir, dl);
    memcpy(out + dl, tail, tl + 1);
    return SS_OK;
}

static int valid_name(const char *s, size_t max) {
    size_t i, n = s ? strlen(s) : 0;
    if (n == 0 || n > max) return 0;
    for (i = 0; i < n; i++) {
        char c = s[i];
        int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                 (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
        if (!ok) return 0;
    }
    return s[0] != '.';
}

/* create the parent directory of a file path */
static int mkparent(const char *file) {
    char buf[PATHBUF];
    char *slash;
    if (strlen(file) >= sizeof buf) return SS_ERR_ARG;
    strcpy(buf, file);
    slash = strrchr(buf, '/');
    if (!slash) return SS_OK;
    *slash = 0;
    return ss_mkdirs(buf);
}

/* ---- persisted state --------------------------------------------------- */
static int load_state(const char *state_dir, ss_manifest *base) {
    char p[PATHBUF], *buf = NULL;
    size_t len = 0;
    int rc;
    ss_manifest_init(base);
    if ((rc = pj(p, sizeof p, state_dir, "state.txt")) != SS_OK) return rc;
    if (!ss_file_exists(p)) return SS_OK; /* never synced: version 0, empty */
    if ((rc = ss_read_file(p, &buf, &len)) != SS_OK) return rc;
    rc = ss_manifest_parse(buf, len, base);
    free(buf);
    return rc;
}

static int save_state(const char *state_dir, ss_manifest *m, uint32_t version) {
    char p[PATHBUF], *text;
    size_t len;
    int rc;
    if ((rc = pj(p, sizeof p, state_dir, "state.txt")) != SS_OK) return rc;
    m->version = version;
    text = ss_manifest_serialize(m, NULL, &len);
    if (!text) return SS_ERR_NOMEM;
    rc = ss_write_file_atomic(p, text, len);
    free(text);
    return rc;
}

/* ---- local backups ----------------------------------------------------- */
static int list_backup_ids(const char *dir, uint32_t **ids, size_t *n) {
    DIR *d = opendir(dir);
    struct dirent *de;
    size_t cap = 0;
    *ids = NULL;
    *n = 0;
    if (!d) return SS_OK;
    while ((de = readdir(d)) != NULL) {
        const char *s = de->d_name;
        char *end;
        unsigned long v;
        if (s[0] != 'b' || s[1] < '0' || s[1] > '9') continue;
        v = strtoul(s + 1, &end, 10);
        if (*end != 0) continue;
        if (*n == cap) {
            size_t nc = cap ? cap * 2 : 8;
            uint32_t *p = (uint32_t *)realloc(*ids, nc * sizeof **ids);
            if (!p) { free(*ids); *ids = NULL; *n = 0; closedir(d); return SS_ERR_NOMEM; }
            *ids = p;
            cap = nc;
        }
        (*ids)[(*n)++] = (uint32_t)v;
    }
    closedir(d);
    return SS_OK;
}

static int make_backup(const char *state_dir, const char *work_dir, int keep) {
    char bdir[PATHBUF], dest[PATHBUF];
    uint32_t *ids = NULL, next = 1;
    uint8_t *flags;
    size_t n, i;
    int rc;
    if ((rc = pj(bdir, sizeof bdir, state_dir, "backups")) != SS_OK) return rc;
    if ((rc = ss_mkdirs(bdir)) != SS_OK) return rc;
    if ((rc = list_backup_ids(bdir, &ids, &n)) != SS_OK) return rc;
    for (i = 0; i < n; i++)
        if (ids[i] >= next) next = ids[i] + 1;
    if (bpath(dest, sizeof dest, bdir, (unsigned)next) != SS_OK) {
        free(ids);
        return SS_ERR_ARG;
    }
    rc = ss_copy_tree(work_dir, dest);
    if (rc != SS_OK) { ss_rmtree(dest); free(ids); return rc; }

    /* prune: ids + the one just made */
    {
        uint32_t *all = (uint32_t *)realloc(ids, (n + 1) * sizeof *all);
        if (!all) { free(ids); return SS_OK; } /* backup exists; pruning can wait */
        ids = all;
        ids[n++] = next;
    }
    flags = (uint8_t *)calloc(n, 1);
    if (flags) {
        ss_retention_select(ids, n, (size_t)keep, flags);
        for (i = 0; i < n; i++) {
            if (!flags[i]) continue;
            if (bpath(dest, sizeof dest, bdir, (unsigned)ids[i]) == SS_OK)
                ss_rmtree(dest);
        }
        free(flags);
    }
    free(ids);
    return SS_OK;
}

/* ---- pull -------------------------------------------------------------- */
static int do_pull(const ss_transport *t, const ss_config *cfg, const char *work,
                   const char *state, ss_manifest *local, ss_manifest *hub,
                   int pending, ss_result *res) {
    ss_manifest writes, deletes;
    char tmpdir[PATHBUF], pend[PATHBUF];
    size_t i;
    int rc = SS_OK;

    ss_manifest_diff(local, hub, &writes, &deletes);
    if ((rc = pj(tmpdir, sizeof tmpdir, state, "tmp")) != SS_OK) goto done;
    if ((rc = pj(pend, sizeof pend, state, "pending")) != SS_OK) goto done;
    ss_rmtree(tmpdir);
    if ((rc = ss_mkdirs(tmpdir)) != SS_OK) goto done;

    /* 1. download + verify everything before touching the live save */
    for (i = 0; i < writes.n; i++) {
        char dst[PATHBUF], hash[SS_HASH_HEX];
        uint64_t size;
        if ((rc = pj(dst, sizeof dst, tmpdir, writes.e[i].hash)) != SS_OK) goto done;
        if (ss_file_exists(dst)) continue; /* identical content already fetched */
        if ((rc = t->get_blob(t->user, writes.e[i].hash, dst)) != SS_OK) goto done;
        if ((rc = ss_sha256_file(dst, hash, &size)) != SS_OK) goto done;
        if (strcmp(hash, writes.e[i].hash) != 0 || size != writes.e[i].size) {
            unlink(dst);
            rc = SS_ERR_HASH;
            goto done;
        }
    }

    /* 2. back up what we're about to overwrite (skipped when resuming a
     *    half-applied pull: the work dir is then not a real save state) */
    if (!pending && local->n > 0 && (writes.n > 0 || deletes.n > 0)) {
        if ((rc = make_backup(state, work, cfg->keep_backups > 0 ? cfg->keep_backups : 3)) != SS_OK)
            goto done;
        res->backed_up = 1;
    }

    /* 3. apply, guarded by a marker so a crash resumes instead of looking
     *    like a local edit */
    {
        char msg[64];
        int n = snprintf(msg, sizeof msg, "version %u\n", (unsigned)hub->version);
        if ((rc = ss_write_file_atomic(pend, msg, (size_t)n)) != SS_OK) goto done;
    }
    for (i = 0; i < writes.n; i++) {
        char src[PATHBUF], dst[PATHBUF];
        if ((rc = pj(src, sizeof src, tmpdir, writes.e[i].hash)) != SS_OK) goto done;
        if ((rc = pj(dst, sizeof dst, work, writes.e[i].path)) != SS_OK) goto done;
        if ((rc = mkparent(dst)) != SS_OK) goto done;
        if ((rc = ss_copy_file(src, dst)) != SS_OK) goto done;
    }
    for (i = 0; i < deletes.n; i++) {
        char dst[PATHBUF];
        if ((rc = pj(dst, sizeof dst, work, deletes.e[i].path)) != SS_OK) goto done;
        unlink(dst);
    }
    if (cfg->after_pull && (rc = cfg->after_pull(cfg->user, work)) != SS_OK) {
        if (rc > 0) rc = SS_ERR_IO;
        goto done; /* marker stays: the pull is redone next run */
    }
    if ((rc = save_state(state, hub, hub->version)) != SS_OK) goto done;
    unlink(pend);
    res->files_down = writes.n;
    res->files_deleted = deletes.n;
    res->version = hub->version;
done:
    if (rc == SS_OK) ss_rmtree(tmpdir);
    ss_manifest_free(&writes);
    ss_manifest_free(&deletes);
    return rc;
}

/* ---- push -------------------------------------------------------------- */
static int do_push(const ss_transport *t, const ss_config *cfg, const char *key,
                   const char *work, const char *state, ss_manifest *local,
                   uint32_t hub_version, ss_result *res) {
    int attempt;
    for (attempt = 0; attempt < 4; attempt++) {
        ss_manifest out;
        uint32_t newv = 0;
        int rc;
        ss_manifest_init(&out);
        rc = t->commit(t->user, key, local, hub_version, cfg->device, &newv, &out);
        if (rc == SS_OK) {
            ss_manifest_free(&out);
            res->version = newv;
            return save_state(state, local, newv);
        }
        if (rc == SS_E_MISSING) {
            size_t i;
            for (i = 0; i < out.n; i++) {
                const ss_entry *src = ss_manifest_find_hash(local, out.e[i].hash);
                char full[PATHBUF];
                int r2;
                if (!src) { ss_manifest_free(&out); return SS_ERR_PROTO; }
                if ((r2 = pj(full, sizeof full, work, src->path)) != SS_OK ||
                    (r2 = t->put_blob(t->user, src->hash, full, src->size)) != SS_OK) {
                    ss_manifest_free(&out);
                    return r2;
                }
                res->files_up++;
            }
            ss_manifest_free(&out);
            continue; /* retry the commit now that blobs are there */
        }
        ss_manifest_free(&out);
        return rc; /* SS_E_CONFLICT or a hard error */
    }
    return SS_ERR_RETRY;
}

/* ---- one decide/act round --------------------------------------------- */
static int round_once(const ss_transport *t, const ss_config *cfg, const char *key,
                      const char *work, const char *state, ss_manifest *base,
                      int pending, ss_result *res) {
    ss_manifest local, hub;
    ss_decision d;
    int rc;

    if ((rc = ss_scan_dir(work, &local)) != SS_OK) return rc;
    ss_manifest_init(&hub);
    if ((rc = t->get_manifest(t->user, key, &hub)) != SS_OK) goto out;
    ss_manifest_sort(&hub);

    if (hub.version < base->version) { rc = SS_ERR_ROLLBACK; goto out; }

    if (pending) { d.action = SS_PULL; d.winner = SS_PULL; }
    else d = ss_decide(base, &local, &hub, cfg->policy);

    if (!pending && d.action == SS_CONFLICT && cfg->on_conflict && local.n > 0) {
        ss_action w = cfg->on_conflict(cfg->user, key, &local, &hub);
        if (w != SS_PUSH && w != SS_PULL) { rc = SS_ERR_SKIPPED; goto out; }
        d.winner = w;
    }

    {
        ss_action act = d.action;
        if (act == SS_CONFLICT) {
            res->conflict_winner = d.winner;
            act = d.winner;
        }
        res->action = d.action;

        switch (act) {
        case SS_NOTHING:
            res->version = base->version;
            rc = SS_OK;
            break;
        case SS_ADOPT:
            rc = save_state(state, &hub, hub.version);
            res->version = hub.version;
            break;
        case SS_PULL:
            rc = do_pull(t, cfg, work, state, &local, &hub, pending, res);
            break;
        case SS_PUSH:
            if (local.n == 0 && !cfg->allow_empty_push) { rc = SS_ERR_EMPTY; break; }
            rc = do_push(t, cfg, key, work, state, &local, hub.version, res);
            if (rc == SS_E_CONFLICT) rc = ROUND_AGAIN;
            break;
        default:
            rc = SS_ERR_PROTO;
        }
    }
out:
    ss_manifest_free(&local);
    ss_manifest_free(&hub);
    return rc;
}

int ss_sync_title(const ss_transport *t, const ss_config *cfg, const char *key,
                  const char *work_dir, const char *state_dir, ss_result *res) {
    ss_manifest base;
    char pend[PATHBUF];
    int rc, round, pending;

    if (!t || !cfg || !key || !work_dir || !state_dir || !res) return SS_ERR_ARG;
    memset(res, 0, sizeof *res);
    res->action = SS_NOTHING;
    if (!valid_name(key, 128) || !valid_name(cfg->device, 64)) return SS_ERR_ARG;
    if ((rc = ss_mkdirs(work_dir)) != SS_OK) return rc;
    if ((rc = ss_mkdirs(state_dir)) != SS_OK) return rc;
    if ((rc = pj(pend, sizeof pend, state_dir, "pending")) != SS_OK) return rc;
    if ((rc = load_state(state_dir, &base)) != SS_OK) return rc;
    pending = ss_file_exists(pend);

    for (round = 0; round < MAX_ROUNDS; round++) {
        memset(res, 0, sizeof *res);
        rc = round_once(t, cfg, key, work_dir, state_dir, &base, pending, res);
        if (rc != ROUND_AGAIN) {
            ss_manifest_free(&base);
            return rc;
        }
    }
    ss_manifest_free(&base);
    return SS_ERR_RETRY;
}

const char *ss_strerror(int code) {
    switch (code) {
    case SS_OK: return "ok";
    case SS_ERR_IO: return "file I/O error";
    case SS_ERR_NET: return "network error";
    case SS_ERR_PROTO: return "unexpected hub response";
    case SS_ERR_EMPTY: return "refused to push an empty save";
    case SS_ERR_HASH: return "downloaded data failed hash check";
    case SS_ERR_RETRY: return "gave up after repeated conflicts with other devices";
    case SS_ERR_ARG: return "bad argument or path too long";
    case SS_ERR_NOMEM: return "out of memory";
    case SS_ERR_ROLLBACK: return "hub is older than this device's last sync";
    case SS_ERR_SKIPPED: return "skipped by user";
    case SS_ERR_AUTH: return "hub rejected the token";
    default: return "unknown error";
    }
}
