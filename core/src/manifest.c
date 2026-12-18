#include "savesync.h"

#include <ctype.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- paths ------------------------------------------------------------- */
int ss_valid_path(const char *p) {
    const char *seg = p;
    size_t len = p ? strlen(p) : 0;
    if (len == 0 || len > 480 || p[0] == '/') return 0;
    for (;; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == '\\' || (c < 32 && c != 0) || c == 127) return 0;
        if (c == '/' || c == 0) {
            size_t sl = (size_t)(p - seg);
            if (sl == 0) return 0;
            if (sl == 1 && seg[0] == '.') return 0;
            if (sl == 2 && seg[0] == '.' && seg[1] == '.') return 0;
            if (c == 0) break;
            seg = p + 1;
        }
    }
    return 1;
}

/* ---- manifest container ------------------------------------------------ */
void ss_manifest_init(ss_manifest *m) { memset(m, 0, sizeof *m); m->sorted = 1; }

void ss_manifest_free(ss_manifest *m) {
    size_t i;
    for (i = 0; i < m->n; i++) free(m->e[i].path);
    free(m->e);
    ss_manifest_init(m);
}

int ss_manifest_add(ss_manifest *m, const char *path, uint64_t size,
                    const char *hash) {
    ss_entry *ne;
    char *dup;
    if (m->n == m->cap) {
        size_t nc = m->cap ? m->cap * 2 : 16;
        ne = (ss_entry *)realloc(m->e, nc * sizeof *ne);
        if (!ne) return SS_ERR_NOMEM;
        m->e = ne;
        m->cap = nc;
    }
    dup = (char *)malloc(strlen(path) + 1);
    if (!dup) return SS_ERR_NOMEM;
    strcpy(dup, path);
    m->e[m->n].path = dup;
    m->e[m->n].size = size;
    strncpy(m->e[m->n].hash, hash, SS_HASH_HEX - 1);
    m->e[m->n].hash[SS_HASH_HEX - 1] = 0;
    m->n++;
    m->sorted = 0;
    return SS_OK;
}

int ss_manifest_copy(ss_manifest *dst, const ss_manifest *src) {
    size_t i;
    ss_manifest_init(dst);
    dst->version = src->version;
    dst->updated = src->updated;
    memcpy(dst->device, src->device, sizeof dst->device);
    for (i = 0; i < src->n; i++) {
        int rc = ss_manifest_add(dst, src->e[i].path, src->e[i].size,
                                 src->e[i].hash);
        if (rc) {
            ss_manifest_free(dst);
            return rc;
        }
    }
    dst->sorted = src->sorted;
    return SS_OK;
}

static int cmp_entry(const void *a, const void *b) {
    return strcmp(((const ss_entry *)a)->path, ((const ss_entry *)b)->path);
}

void ss_manifest_sort(ss_manifest *m) {
    if (!m->sorted && m->n > 1) qsort(m->e, m->n, sizeof *m->e, cmp_entry);
    m->sorted = 1;
}

const ss_entry *ss_manifest_find(ss_manifest *m, const char *path) {
    size_t lo = 0, hi = m->n;
    ss_manifest_sort(m);
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        int c = strcmp(path, m->e[mid].path);
        if (c == 0) return &m->e[mid];
        if (c < 0) hi = mid; else lo = mid + 1;
    }
    return NULL;
}

const ss_entry *ss_manifest_find_hash(const ss_manifest *m, const char *hash) {
    size_t i;
    for (i = 0; i < m->n; i++)
        if (strcmp(m->e[i].hash, hash) == 0) return &m->e[i];
    return NULL;
}

int ss_manifest_equal(ss_manifest *a, ss_manifest *b) {
    size_t i;
    if (a->n != b->n) return 0;
    ss_manifest_sort(a);
    ss_manifest_sort(b);
    for (i = 0; i < a->n; i++) {
        if (strcmp(a->e[i].path, b->e[i].path) != 0 ||
            a->e[i].size != b->e[i].size ||
            strcmp(a->e[i].hash, b->e[i].hash) != 0)
            return 0;
    }
    return 1;
}

void ss_manifest_diff(ss_manifest *from, ss_manifest *to, ss_manifest *writes,
                      ss_manifest *deletes) {
    size_t i = 0, j = 0;
    ss_manifest_init(writes);
    ss_manifest_init(deletes);
    ss_manifest_sort(from);
    ss_manifest_sort(to);
    while (i < from->n || j < to->n) {
        int c;
        if (i >= from->n) c = 1;
        else if (j >= to->n) c = -1;
        else c = strcmp(from->e[i].path, to->e[j].path);
        if (c < 0) {
            ss_manifest_add(deletes, from->e[i].path, from->e[i].size,
                            from->e[i].hash);
            i++;
        } else if (c > 0) {
            ss_manifest_add(writes, to->e[j].path, to->e[j].size, to->e[j].hash);
            j++;
        } else {
            if (from->e[i].size != to->e[j].size ||
                strcmp(from->e[i].hash, to->e[j].hash) != 0)
                ss_manifest_add(writes, to->e[j].path, to->e[j].size,
                                to->e[j].hash);
            i++;
            j++;
        }
    }
    ss_manifest_sort(writes);
    ss_manifest_sort(deletes);
}

/* ---- text format ------------------------------------------------------- */
char *ss_manifest_serialize(ss_manifest *m, const char *extra_headers,
                            size_t *len) {
    size_t i, cap, used = 0;
    char *out;
    size_t extra = extra_headers ? strlen(extra_headers) : 0;
    ss_manifest_sort(m);
    cap = 256 + extra;
    for (i = 0; i < m->n; i++) cap += strlen(m->e[i].path) + 100;
    out = (char *)malloc(cap);
    if (!out) return NULL;
    used += (size_t)snprintf(out + used, cap - used, "version %" PRIu32 "\n",
                             m->version);
    if (m->device[0])
        used += (size_t)snprintf(out + used, cap - used, "device %s\n",
                                 m->device);
    used += (size_t)snprintf(out + used, cap - used, "updated %" PRId64 "\n",
                             m->updated);
    if (extra) {
        memcpy(out + used, extra_headers, extra);
        used += extra;
    }
    for (i = 0; i < m->n; i++)
        used += (size_t)snprintf(out + used, cap - used, "%s %" PRIu64 " %s\n",
                                 m->e[i].hash, m->e[i].size, m->e[i].path);
    if (len) *len = used;
    return out;
}

static int is_hash(const char *s) {
    int i;
    for (i = 0; i < 64; i++)
        if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f')))
            return 0;
    return 1;
}

int ss_manifest_parse(const char *text, size_t len, ss_manifest *out) {
    size_t pos = 0;
    ss_manifest_init(out);
    while (pos < len) {
        const char *line = text + pos;
        const char *nl = (const char *)memchr(line, '\n', len - pos);
        size_t ll = nl ? (size_t)(nl - line) : len - pos;
        pos += ll + (nl ? 1 : 0);
        if (ll == 0) continue;
        if (ll >= 66 && line[64] == ' ' && is_hash(line)) {
            char hash[SS_HASH_HEX], *path;
            const char *sz = line + 65, *end = line + ll, *sp = sz;
            uint64_t size = 0;
            int rc;
            memcpy(hash, line, 64);
            hash[64] = 0;
            while (sp < end && isdigit((unsigned char)*sp)) {
                size = size * 10 + (uint64_t)(*sp - '0');
                sp++;
            }
            if (sp == sz || sp >= end || *sp != ' ') goto proto;
            path = (char *)malloc((size_t)(end - sp));
            if (!path) { ss_manifest_free(out); return SS_ERR_NOMEM; }
            memcpy(path, sp + 1, (size_t)(end - sp - 1));
            path[end - sp - 1] = 0;
            if (!ss_valid_path(path)) { free(path); goto proto; }
            rc = ss_manifest_add(out, path, size, hash);
            free(path);
            if (rc) { ss_manifest_free(out); return rc; }
        } else {
            char buf[160];
            size_t n = ll < sizeof buf - 1 ? ll : sizeof buf - 1;
            memcpy(buf, line, n);
            buf[n] = 0;
            if (strncmp(buf, "version ", 8) == 0)
                out->version = (uint32_t)strtoul(buf + 8, NULL, 10);
            else if (strncmp(buf, "updated ", 8) == 0)
                out->updated = (int64_t)strtoll(buf + 8, NULL, 10);
            else if (strncmp(buf, "device ", 7) == 0) {
                strncpy(out->device, buf + 7, sizeof out->device - 1);
                out->device[sizeof out->device - 1] = 0;
            } /* unknown headers are ignored for forward compatibility */
        }
    }
    ss_manifest_sort(out);
    {
        size_t i; /* duplicate paths are a protocol error */
        for (i = 1; i < out->n; i++)
            if (strcmp(out->e[i - 1].path, out->e[i].path) == 0) goto proto;
    }
    return SS_OK;
proto:
    ss_manifest_free(out);
    return SS_ERR_PROTO;
}

int ss_hashlist_parse(const char *text, size_t len, ss_manifest *out) {
    size_t pos = 0;
    ss_manifest_init(out);
    while (pos < len) {
        const char *line = text + pos;
        const char *nl = (const char *)memchr(line, '\n', len - pos);
        size_t ll = nl ? (size_t)(nl - line) : len - pos;
        pos += ll + (nl ? 1 : 0);
        if (ll == 0) continue;
        if (ll != 64 || !is_hash(line)) {
            ss_manifest_free(out);
            return SS_ERR_PROTO;
        } else {
            char hash[SS_HASH_HEX];
            int rc;
            memcpy(hash, line, 64);
            hash[64] = 0;
            rc = ss_manifest_add(out, "", 0, hash);
            if (rc) { ss_manifest_free(out); return rc; }
        }
    }
    return SS_OK;
}

/* ---- decisions --------------------------------------------------------- */
ss_decision ss_decide(ss_manifest *base, ss_manifest *local, ss_manifest *hub,
                      ss_policy policy) {
    ss_decision d;
    int local_changed = !ss_manifest_equal(local, base);
    int hub_changed = hub->version != base->version;
    d.winner = SS_PULL;

    if (!local_changed && !hub_changed) { d.action = SS_NOTHING; return d; }
    if (local_changed && !hub_changed)  { d.action = SS_PUSH;    return d; }
    if (!local_changed && hub_changed)  { d.action = SS_PULL;    return d; }

    /* both changed */
    if (ss_manifest_equal(local, hub)) { d.action = SS_ADOPT; return d; }

    d.action = SS_CONFLICT;
    if (local->n == 0) { d.winner = SS_PULL; return d; } /* never push "nothing" */
    switch (policy) {
    case SS_POLICY_LOCAL_WINS: d.winner = SS_PUSH; break;
    case SS_POLICY_NEWEST:
        d.winner = (local->updated > 0 && local->updated > hub->updated)
                       ? SS_PUSH : SS_PULL;
        break;
    default: d.winner = SS_PULL; break;
    }
    return d;
}

/* ---- retention --------------------------------------------------------- */
void ss_retention_select(const uint32_t *ids, size_t n, size_t keep,
                         uint8_t *flags) {
    size_t i, j;
    for (i = 0; i < n; i++) {
        size_t newer = 0; /* how many ids are strictly newer than ids[i] */
        for (j = 0; j < n; j++)
            if (ids[j] > ids[i]) newer++;
        flags[i] = newer >= keep ? 1 : 0;
    }
}
