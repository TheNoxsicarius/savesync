/*
 * savesync core: portable C99, no console-specific calls.
 *
 * Platform layers (Switch 1 sysmodule, Switch 2 kaiHEN plugin) only need to:
 *   1. mirror a title's save archive into a plain "work" directory on the SD
 *      card before calling ss_sync_title(), and copy it back afterwards if
 *      res.files_down/files_deleted > 0;
 *   2. supply an ss_transport (ss_http_transport() is provided).
 *
 * Everything here uses stdio/dirent/stat, which devkitPro's newlib provides.
 */
#ifndef SAVESYNC_H
#define SAVESYNC_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SS_HASH_HEX 65 /* 64 hex chars + NUL */

/* ---- status codes ------------------------------------------------------ */
enum {
    SS_OK = 0,
    SS_E_CONFLICT = 1,   /* transport: hub's version moved; `out` = hub manifest */
    SS_E_MISSING = 2,    /* transport: hub lacks blobs; `out` = hashes (empty paths) */
    SS_ERR_IO = -1,
    SS_ERR_NET = -2,
    SS_ERR_PROTO = -3,
    SS_ERR_EMPTY = -4,    /* refused to push an empty save over existing data */
    SS_ERR_HASH = -5,     /* downloaded blob did not match its hash */
    SS_ERR_RETRY = -6,    /* gave up after repeated races with other devices */
    SS_ERR_ARG = -7,
    SS_ERR_NOMEM = -8,
    SS_ERR_ROLLBACK = -9, /* hub version is older than what we last synced */
    SS_ERR_SKIPPED = -10, /* user declined to resolve a conflict; nothing changed */
    SS_ERR_AUTH = -11     /* the hub rejected our token (HTTP 401) */
};

/* ---- sha256 ------------------------------------------------------------ */
typedef struct {
    uint32_t s[8];
    uint64_t len;
    uint8_t buf[64];
    size_t n;
} ss_sha256_ctx;

void ss_sha256_init(ss_sha256_ctx *c);
void ss_sha256_update(ss_sha256_ctx *c, const void *data, size_t len);
void ss_sha256_final(ss_sha256_ctx *c, uint8_t out[32]);
void ss_sha256_hex(const void *data, size_t len, char out[SS_HASH_HEX]);
int ss_sha256_file(const char *path, char out[SS_HASH_HEX], uint64_t *size);

/* ---- manifests --------------------------------------------------------- */
typedef struct {
    char *path; /* relative, '/'-separated; "" in hash-only lists */
    uint64_t size;
    char hash[SS_HASH_HEX];
} ss_entry;

typedef struct {
    ss_entry *e;
    size_t n, cap;
    int sorted;
    uint32_t version;  /* hub-assigned; 0 = nothing on hub yet */
    char device[65];
    int64_t updated;   /* hub: commit time. local scan: newest file mtime */
} ss_manifest;

void ss_manifest_init(ss_manifest *m);
void ss_manifest_free(ss_manifest *m);
int ss_manifest_add(ss_manifest *m, const char *path, uint64_t size, const char *hash);
int ss_manifest_copy(ss_manifest *dst, const ss_manifest *src);
void ss_manifest_sort(ss_manifest *m);
/* binary search by path; manifest must be sorted. NULL if absent. */
const ss_entry *ss_manifest_find(ss_manifest *m, const char *path);
/* first entry with this hash, or NULL (linear) */
const ss_entry *ss_manifest_find_hash(const ss_manifest *m, const char *hash);
/* same paths, sizes, hashes (headers ignored) */
int ss_manifest_equal(ss_manifest *a, ss_manifest *b);
/* writes = entries of `to` that are new/different vs `from`;
 * deletes = entries of `from` absent from `to`. */
void ss_manifest_diff(ss_manifest *from, ss_manifest *to,
                      ss_manifest *writes, ss_manifest *deletes);

/* Returns malloc'd NUL-terminated text. extra_headers may be NULL. */
char *ss_manifest_serialize(ss_manifest *m, const char *extra_headers, size_t *len);
int ss_manifest_parse(const char *text, size_t len, ss_manifest *out);
/* one sha256 hex per line -> entries with empty paths */
int ss_hashlist_parse(const char *text, size_t len, ss_manifest *out);

/* relative '/'-separated path, no '.', '..', backslash or control chars */
int ss_valid_path(const char *p);

/* ---- decisions --------------------------------------------------------- */
typedef enum {
    SS_NOTHING,
    SS_PUSH,
    SS_PULL,
    SS_ADOPT,   /* local already equals hub: just record the hub version */
    SS_CONFLICT /* both sides changed; see ss_decision.winner */
} ss_action;

typedef enum {
    SS_POLICY_HUB_WINS,   /* safest default */
    SS_POLICY_LOCAL_WINS,
    SS_POLICY_NEWEST      /* compare local newest mtime to hub commit time */
} ss_policy;

typedef struct {
    ss_action action;
    ss_action winner; /* SS_PUSH or SS_PULL, valid when action == SS_CONFLICT */
} ss_decision;

/*
 * base         what this device last synced (version 0 / empty if never)
 * local/hub    current local scan and the hub's head manifest
 * A conflict never discards data: the loser survives in hub history (when
 * local loses to a push it's the other way round) or in a local backup.
 * Device clocks can be wrong; NEWEST is a convenience, not a guarantee.
 */
ss_decision ss_decide(ss_manifest *base, ss_manifest *local, ss_manifest *hub,
                      ss_policy policy);

/* Marks which of `ids` to delete so only the newest `keep` remain. */
void ss_retention_select(const uint32_t *ids, size_t n, size_t keep,
                         uint8_t *delete_flags);

/* ---- filesystem helpers (POSIX subset) -------------------------------- */
int ss_mkdirs(const char *path);
int ss_file_exists(const char *path);
int ss_read_file(const char *path, char **buf, size_t *len); /* NUL-terminated */
int ss_write_file_atomic(const char *path, const void *buf, size_t len);
int ss_copy_file(const char *src, const char *dst);
int ss_copy_tree(const char *src, const char *dst);
int ss_rmtree(const char *path);
/* hash every regular file under root into m (sorted); sets m->updated */
int ss_scan_dir(const char *root, ss_manifest *m);

/* ---- transport --------------------------------------------------------- */
typedef struct ss_transport {
    void *user;
    /* Unknown titles must yield an empty manifest with version 0. */
    int (*get_manifest)(void *user, const char *key, ss_manifest *out);
    /* Returns SS_OK (new_version set), SS_E_CONFLICT, SS_E_MISSING or <0.
     * `m` need not have headers set; base/device are passed separately. */
    int (*commit)(void *user, const char *key, ss_manifest *m, uint32_t base,
                  const char *device, uint32_t *new_version, ss_manifest *out);
    int (*put_blob)(void *user, const char *hash, const char *src_path,
                    uint64_t size);
    int (*get_blob)(void *user, const char *hash, const char *dst_path);
    /* Optional (may be NULL): every title the hub knows, as entries with
     * path = key and size = current hub version. Cheap "what changed?" probe. */
    int (*list_titles)(void *user, ss_manifest *out);
} ss_transport;

/* Plain-HTTP transport over BSD sockets. For TLS, put a reverse proxy in
 * front of the hub or swap in a libcurl/mbedtls transport (same interface). */
typedef struct {
    char host[128];
    char port[8];
    char token[128];
} ss_http_cfg;
ss_transport ss_http_transport(ss_http_cfg *cfg);

/* ---- engine ------------------------------------------------------------ */
/* Zero-initialise before filling in (memset or `= {0}`): new optional fields
 * are appended over time and an unset one must read as NULL/0. */
typedef struct {
    const char *device;   /* unique per console, [A-Za-z0-9._-]{1,64} */
    ss_policy policy;
    int keep_backups;     /* local pre-overwrite backups kept per title (0 = 3) */
    int allow_empty_push; /* default 0: never propagate "all files deleted" */

    /* Optional (append-only fields; zero = unused). `user` is passed to both. */
    void *user;
    /* Called on a real conflict instead of `policy`. Return SS_PUSH (keep
     * this device's save), SS_PULL (take the hub's) or anything else to skip
     * (sync returns SS_ERR_SKIPPED, nothing changes). Not called when the
     * local save is empty: an empty save always loses. Console mirrors have
     * meaningless mtimes, so platform layers should prefer asking the user
     * over SS_POLICY_NEWEST. */
    ss_action (*on_conflict)(void *user, const char *key, ss_manifest *local,
                             ss_manifest *hub);
    /* Called after a pull has been fully applied to work_dir, BEFORE the sync
     * state is recorded. Use it to write work_dir back into the real save
     * archive and commit. If it fails, the pull stays pending and is redone
     * on the next run, so a failed write-back can never be mistaken for a
     * local edit. */
    int (*after_pull)(void *user, const char *work_dir);
} ss_config;

typedef struct {
    ss_action action;       /* what was actually done */
    ss_action conflict_winner;
    uint32_t version;       /* version this device is now synced to */
    size_t files_up, files_down, files_deleted;
    int backed_up;
} ss_result;

/*
 * work_dir  : plain-file mirror of the save (the platform layer fills it)
 * state_dir : private per-title dir for sync state, temp files and backups
 * key       : title key, e.g. "0100ABCD01234000_alex" ([A-Za-z0-9._-])
 */
int ss_sync_title(const ss_transport *t, const ss_config *cfg, const char *key,
                  const char *work_dir, const char *state_dir, ss_result *res);

const char *ss_strerror(int code);

#ifdef __cplusplus
}
#endif
#endif
