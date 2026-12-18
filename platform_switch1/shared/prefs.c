#include "prefs.h"

#include <ctype.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void scopy(char *dst, size_t n, const char *src) {
    size_t l = strlen(src);
    if (l >= n) l = n - 1;
    memcpy(dst, src, l);
    dst[l] = 0;
}

static char *trim(char *s) {
    char *e;
    while (*s && isspace((unsigned char)*s)) s++;
    e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1])) *--e = 0;
    return s;
}

void prefs_defaults(prefs_t *p) {
    memset(p, 0, sizeof *p);
    scopy(p->port, sizeof p->port, PREFS_DEF_PORT);
    p->policy = PREFS_POL_ASK;
    p->keep_backups = PREFS_DEF_KEEP;
    p->interval_min = PREFS_DEF_INTERVAL;
    p->boot_delay_s = PREFS_DEF_BOOT;
    p->exit_delay_s = PREFS_DEF_EXIT;
}

static void sanitize(char *dst, size_t n, const char *src) {
    size_t i = 0;
    for (; *src && i + 1 < n; src++, i++) {
        unsigned char c = (unsigned char)*src;
        dst[i] = (isalnum(c) || c == '.' || c == '_' || c == '-') ? (char)c : '_';
    }
    dst[i] = 0;
    if (dst[0] == 0) { /* empty: make it a valid one-character name (and keep it terminated) */
        dst[0] = '_';
        dst[1] = 0;
    } else if (dst[0] == '.') {
        dst[0] = '_'; /* keys must not start with '.' */
    }
}

void prefs_alias_from(const char *src, char *dst, size_t n) {
    size_t i;
    sanitize(dst, n, src);
    for (i = 0; dst[i]; i++) dst[i] = (char)tolower((unsigned char)dst[i]);
}

/* ---- validation ---------------------------------------------------------- */
static int bad(char *err, size_t en, const char *msg) {
    if (err && en) scopy(err, en, msg);
    return -1;
}

int prefs_check_host(const char *v, char *err, size_t en) {
    size_t i;
    if (!*v) return bad(err, en, "Enter the hub's IP address or name");
    if (strlen(v) > 127) return bad(err, en, "At most 127 characters");
    for (i = 0; v[i]; i++)
        if (isspace((unsigned char)v[i]) || v[i] == '/' || v[i] == ':')
            return bad(err, en, "No spaces, slashes or ':' (port goes in its own field)");
    return 0;
}

int prefs_check_port(const char *v, char *err, size_t en) {
    size_t i;
    long n = 0;
    if (!*v) return bad(err, en, "Enter a port (usually 8484)");
    if (strlen(v) > 5) return bad(err, en, "Port must be 1-65535");
    for (i = 0; v[i]; i++) {
        if (!isdigit((unsigned char)v[i])) return bad(err, en, "Digits only");
        n = n * 10 + (v[i] - '0');
        if (n > 65535) return bad(err, en, "Port must be 1-65535");
    }
    if (n < 1) return bad(err, en, "Port must be 1-65535");
    return 0;
}

int prefs_check_device(const char *v, char *err, size_t en) {
    size_t i, l = strlen(v);
    if (!l) return bad(err, en, "Give this console a unique name");
    if (l > 64) return bad(err, en, "At most 64 characters");
    for (i = 0; i < l; i++) {
        unsigned char c = (unsigned char)v[i];
        if (!(isalnum(c) || c == '.' || c == '_' || c == '-'))
            return bad(err, en, "Letters, digits, . _ - only");
    }
    return 0;
}

int prefs_check_token(const char *v, char *err, size_t en) {
    size_t i, l = strlen(v);
    if (l > 127) return bad(err, en, "At most 127 characters");
    for (i = 0; i < l; i++)
        if ((unsigned char)v[i] < 32 || v[i] == 127) return bad(err, en, "No control characters");
    if (l && (isspace((unsigned char)v[0]) || isspace((unsigned char)v[l - 1])))
        return bad(err, en, "No leading or trailing spaces");
    return 0;
}

int prefs_validate(const prefs_t *p, char *err, size_t en) {
    if (prefs_check_host(p->host, err, en)) return -1;
    if (prefs_check_port(p->port, err, en)) return -1;
    if (prefs_check_device(p->device, err, en)) return -1;
    if (prefs_check_token(p->token, err, en)) return -1;
    if (p->interval_min < 0 || p->interval_min > 1440) return bad(err, en, "Hub check interval must be 0-1440 minutes");
    if (p->boot_delay_s < 0 || p->boot_delay_s > 3600) return bad(err, en, "Boot delay must be 0-3600 seconds");
    if (p->exit_delay_s < 1 || p->exit_delay_s > 600) return bad(err, en, "Exit delay must be 1-600 seconds");
    if (p->keep_backups < 1 || p->keep_backups > 50) return bad(err, en, "Backups kept must be 1-50");
    return 0;
}

/* ---- parsing ------------------------------------------------------------- */
static int parse_tid(const char *v, uint64_t *tid, const char **rest) {
    char *end;
    *tid = strtoull(v, &end, 16);
    if (end - v != 16 || (*end && !isspace((unsigned char)*end))) return -1;
    *rest = end;
    return 0;
}

int prefs_parse(char *text, prefs_t *p, int strict, char *err, size_t en) {
    char *save = NULL, *line;
    int lineno = 0;
    prefs_defaults(p);
#define FAIL(...) do { snprintf(err, en, __VA_ARGS__); return -1; } while (0)

    for (line = strtok_r(text, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        char *eq, *k, *v;
        lineno++;
        line = trim(line);
        if (!*line || *line == '#' || *line == ';') continue;
        eq = strchr(line, '=');
        if (!eq) FAIL("config line %d: expected key=value", lineno);
        *eq = 0;
        k = trim(line);
        v = trim(eq + 1);

        if (!strcmp(k, "host")) scopy(p->host, sizeof p->host, v);
        else if (!strcmp(k, "port")) scopy(p->port, sizeof p->port, v);
        else if (!strcmp(k, "token")) scopy(p->token, sizeof p->token, v);
        else if (!strcmp(k, "device")) scopy(p->device, sizeof p->device, v);
        else if (!strcmp(k, "keep_backups")) {
            p->keep_backups = atoi(v);
            if (p->keep_backups <= 0) p->keep_backups = PREFS_DEF_KEEP; /* 0 has always meant "default" */
        } else if (!strcmp(k, "interval")) {
            p->interval_min = atoi(v);
            if (p->interval_min < 0 || p->interval_min > 1440) FAIL("config line %d: interval must be 0-1440 minutes", lineno);
        } else if (!strcmp(k, "boot_delay")) {
            p->boot_delay_s = atoi(v);
            if (p->boot_delay_s < 0 || p->boot_delay_s > 3600) FAIL("config line %d: boot_delay must be 0-3600 seconds", lineno);
        } else if (!strcmp(k, "exit_delay")) {
            p->exit_delay_s = atoi(v);
            if (p->exit_delay_s < 1 || p->exit_delay_s > 600) FAIL("config line %d: exit_delay must be 1-600 seconds", lineno);
        } else if (!strcmp(k, "policy")) {
            if (!strcmp(v, "ask")) p->policy = PREFS_POL_ASK;
            else if (!strcmp(v, "hub")) p->policy = PREFS_POL_HUB;
            else if (!strcmp(v, "local")) p->policy = PREFS_POL_LOCAL;
            else FAIL("config line %d: policy must be ask, hub or local", lineno);
        } else if (!strcmp(k, "title") || !strcmp(k, "exclude")) {
            int is_title = k[0] == 't';
            uint64_t tid;
            const char *rest;
            prefs_title *arr = is_title ? p->titles : p->excl;
            int *n = is_title ? &p->ntitles : &p->nexcl;
            int cap = is_title ? PREFS_MAX_TITLES : PREFS_MAX_EXCL;
            if (parse_tid(v, &tid, &rest) != 0) FAIL("config line %d: %s needs a 16-digit hex ID", lineno, k);
            if (*n >= cap) FAIL("too many %s lines (max %d)", k, cap);
            arr[*n].tid = tid;
            scopy(arr[*n].name, sizeof arr[*n].name, trim((char *)rest));
            (*n)++;
        } else if (!strcmp(k, "user")) {
            char *bar = strchr(v, '|');
            if (!bar || p->nusers >= PREFS_MAX_USERS) FAIL("config line %d: user must look like Nickname|alias", lineno);
            *bar = 0;
            scopy(p->users[p->nusers].nick, sizeof p->users[0].nick, trim(v));
            prefs_alias_from(trim(bar + 1), p->users[p->nusers].alias, sizeof p->users[0].alias);
            p->nusers++;
        } else {
            FAIL("config line %d: unknown key '%s'", lineno, k);
        }
    }
#undef FAIL
    if (strict) {
        if (!p->host[0]) { snprintf(err, en, "config: host is required"); return -1; }
        if (!p->device[0]) { snprintf(err, en, "config: device is required (a unique name for this console)"); return -1; }
        if (prefs_check_device(p->device, NULL, 0)) { snprintf(err, en, "config: device may only use letters, digits . _ -"); return -1; }
    }
    return 0;
}

/* ---- rendering ----------------------------------------------------------- */
typedef struct { char *buf; size_t len, cap; } sb_t;

static int sb_add(sb_t *b, const char *s) {
    size_t l = strlen(s);
    if (b->len + l + 1 > b->cap) {
        size_t nc = (b->cap ? b->cap : 256);
        char *nb;
        while (nc < b->len + l + 1) nc *= 2;
        nb = (char *)realloc(b->buf, nc);
        if (!nb) return -1;
        b->buf = nb;
        b->cap = nc;
    }
    memcpy(b->buf + b->len, s, l + 1);
    b->len += l;
    return 0;
}

enum { K_HOST, K_PORT, K_TOKEN, K_DEVICE, K_POLICY, K_KEEP, K_INTERVAL, K_BOOT, K_EXIT, K_NSCALAR };
static const char *k_names[K_NSCALAR] = {"host", "port", "token", "device", "policy", "keep_backups",
                                         "interval", "boot_delay", "exit_delay"};

static void scalar_value(const prefs_t *p, int k, char *out, size_t n) {
    static const char *pol[] = {"ask", "hub", "local"};
    switch (k) {
    case K_HOST: scopy(out, n, p->host); break;
    case K_PORT: scopy(out, n, p->port); break;
    case K_TOKEN: scopy(out, n, p->token); break;
    case K_DEVICE: scopy(out, n, p->device); break;
    case K_POLICY: scopy(out, n, pol[p->policy < 0 || p->policy > 2 ? 0 : p->policy]); break;
    case K_KEEP: snprintf(out, n, "%d", p->keep_backups); break;
    case K_INTERVAL: snprintf(out, n, "%d", p->interval_min); break;
    case K_BOOT: snprintf(out, n, "%d", p->boot_delay_s); break;
    default: snprintf(out, n, "%d", p->exit_delay_s); break;
    }
}

/* write a key even at its default if the file already had it; otherwise only when it differs */
static int scalar_is_default(const prefs_t *p, int k) {
    switch (k) {
    case K_POLICY: return p->policy == PREFS_POL_ASK;
    case K_KEEP: return p->keep_backups == PREFS_DEF_KEEP;
    case K_INTERVAL: return p->interval_min == PREFS_DEF_INTERVAL;
    case K_BOOT: return p->boot_delay_s == PREFS_DEF_BOOT;
    case K_EXIT: return p->exit_delay_s == PREFS_DEF_EXIT;
    case K_PORT: return !strcmp(p->port, PREFS_DEF_PORT);
    default: return 0; /* host/token/device: always written */
    }
}

static int emit_kv(sb_t *b, const char *k, const char *v) {
    return sb_add(b, k) || sb_add(b, " = ") || sb_add(b, v) || sb_add(b, "\n");
}

char *prefs_render(const char *old_text, const prefs_t *p) {
    sb_t b = {0};
    int written[K_NSCALAR] = {0}, had[K_NSCALAR] = {0};
    char val[160];
    int i;

    if (!old_text) {
        if (sb_add(&b, "# SaveSync settings. Edited by the app; you can also edit this file by hand.\n\n")) goto oom;
    } else {
        const char *s = old_text;
        while (*s) {
            const char *nl = strchr(s, '\n');
            size_t ll = nl ? (size_t)(nl - s) : strlen(s);
            char line[512], *t, *eq, *k;
            int kind = -1, list = 0;
            scopy(line, sizeof line, ""); /* NUL-init */
            if (ll >= sizeof line) ll = sizeof line - 1;
            memcpy(line, s, ll);
            line[ll] = 0;
            t = trim(line);
            if (*t && *t != '#' && *t != ';' && (eq = strchr(t, '=')) != NULL) {
                *eq = 0;
                k = trim(t);
                for (i = 0; i < K_NSCALAR; i++) if (!strcmp(k, k_names[i])) kind = i;
                list = !strcmp(k, "user") || !strcmp(k, "exclude") || !strcmp(k, "title");
            }
            if (kind >= 0) {
                had[kind] = 1;
                if (!written[kind]) { /* first occurrence is replaced, duplicates dropped */
                    scalar_value(p, kind, val, sizeof val);
                    if (emit_kv(&b, k_names[kind], val)) goto oom;
                    written[kind] = 1;
                }
            } else if (list) {
                /* dropped here, re-added below from the model */
            } else {
                char keep[520];
                memcpy(keep, s, ll);
                keep[ll] = 0;
                if (sb_add(&b, keep) || sb_add(&b, "\n")) goto oom;
            }
            s += ll + (nl ? 1 : 0);
        }
    }
    for (i = 0; i < K_NSCALAR; i++) {
        if (written[i]) continue;
        if (!had[i] && scalar_is_default(p, i)) continue;
        if ((i == K_TOKEN) && !p->token[0] && !had[i]) continue;
        scalar_value(p, i, val, sizeof val);
        if (emit_kv(&b, k_names[i], val)) goto oom;
    }
    if (p->nusers + p->nexcl + p->ntitles > 0 && sb_add(&b, "\n")) goto oom;
    for (i = 0; i < p->ntitles; i++) {
        snprintf(val, sizeof val, "%016" PRIX64 "%s%s", p->titles[i].tid, p->titles[i].name[0] ? " " : "", p->titles[i].name);
        if (emit_kv(&b, "title", val)) goto oom;
    }
    for (i = 0; i < p->nexcl; i++) {
        snprintf(val, sizeof val, "%016" PRIX64 "%s%s", p->excl[i].tid, p->excl[i].name[0] ? " " : "", p->excl[i].name);
        if (emit_kv(&b, "exclude", val)) goto oom;
    }
    for (i = 0; i < p->nusers; i++) {
        snprintf(val, sizeof val, "%s|%s", p->users[i].nick, p->users[i].alias);
        if (emit_kv(&b, "user", val)) goto oom;
    }
    if (!b.buf && sb_add(&b, "")) goto oom;
    return b.buf;
oom:
    free(b.buf);
    return NULL;
}

int prefs_equal(const prefs_t *a, const prefs_t *b) {
    int i;
    if (strcmp(a->host, b->host) || strcmp(a->port, b->port) || strcmp(a->token, b->token) ||
        strcmp(a->device, b->device)) return 0;
    if (a->policy != b->policy || a->keep_backups != b->keep_backups || a->interval_min != b->interval_min ||
        a->boot_delay_s != b->boot_delay_s || a->exit_delay_s != b->exit_delay_s) return 0;
    if (a->ntitles != b->ntitles || a->nexcl != b->nexcl || a->nusers != b->nusers) return 0;
    for (i = 0; i < a->ntitles; i++)
        if (a->titles[i].tid != b->titles[i].tid || strcmp(a->titles[i].name, b->titles[i].name)) return 0;
    for (i = 0; i < a->nexcl; i++)
        if (a->excl[i].tid != b->excl[i].tid || strcmp(a->excl[i].name, b->excl[i].name)) return 0;
    for (i = 0; i < a->nusers; i++)
        if (strcmp(a->users[i].nick, b->users[i].nick) || strcmp(a->users[i].alias, b->users[i].alias)) return 0;
    return 1;
}

/* ---- GUI helpers --------------------------------------------------------- */
static int find_tid(const prefs_title *a, int n, uint64_t tid) {
    int i;
    for (i = 0; i < n; i++) if (a[i].tid == tid) return i;
    return -1;
}

static void remove_at(prefs_title *a, int *n, int i) {
    memmove(&a[i], &a[i + 1], (size_t)(*n - i - 1) * sizeof a[0]);
    (*n)--;
}

int prefs_game_enabled(const prefs_t *p, uint64_t tid) {
    if (find_tid(p->excl, p->nexcl, tid) >= 0) return 0;
    if (p->ntitles > 0) return find_tid(p->titles, p->ntitles, tid) >= 0;
    return 1;
}

void prefs_set_game(prefs_t *p, uint64_t tid, const char *name, int enabled) {
    int i;
    if (enabled) {
        if ((i = find_tid(p->excl, p->nexcl, tid)) >= 0) remove_at(p->excl, &p->nexcl, i);
        if (p->ntitles > 0 && find_tid(p->titles, p->ntitles, tid) < 0 && p->ntitles < PREFS_MAX_TITLES) {
            p->titles[p->ntitles].tid = tid;
            scopy(p->titles[p->ntitles].name, sizeof p->titles[0].name, name ? name : "");
            p->ntitles++;
        }
    } else {
        if (p->ntitles > 0) {
            if ((i = find_tid(p->titles, p->ntitles, tid)) >= 0) remove_at(p->titles, &p->ntitles, i);
        } else if (find_tid(p->excl, p->nexcl, tid) < 0 && p->nexcl < PREFS_MAX_EXCL) {
            p->excl[p->nexcl].tid = tid;
            scopy(p->excl[p->nexcl].name, sizeof p->excl[0].name, name ? name : "");
            p->nexcl++;
        }
    }
}

void prefs_profiles_get(const prefs_t *p, const char (*nicks)[40], int n, prefs_profile *rows) {
    int i, m;
    for (i = 0; i < n; i++) {
        memset(&rows[i], 0, sizeof rows[i]);
        scopy(rows[i].nick, sizeof rows[i].nick, nicks[i]);
        prefs_alias_from(nicks[i], rows[i].alias, sizeof rows[i].alias);
        rows[i].enabled = p->nusers == 0;
        for (m = 0; m < p->nusers; m++)
            if (!strcmp(p->users[m].nick, nicks[i])) {
                rows[i].enabled = 1;
                scopy(rows[i].alias, sizeof rows[i].alias, p->users[m].alias);
            }
    }
}

int prefs_profiles_apply(prefs_t *p, const prefs_profile *rows, int n) {
    prefs_user keep[PREFS_MAX_USERS];
    int nkeep = 0, i, m, enabled = 0, all_default = 1;
    char def[48];

    for (i = 0; i < n; i++) {
        if (rows[i].enabled) enabled++;
        prefs_alias_from(rows[i].nick, def, sizeof def);
        if (!rows[i].enabled || strcmp(def, rows[i].alias)) all_default = 0;
    }
    if (enabled == 0) return -1;
    /* mappings for profiles that are not on this console right now stay as they were */
    for (m = 0; m < p->nusers; m++) {
        int present = 0;
        for (i = 0; i < n; i++) if (!strcmp(rows[i].nick, p->users[m].nick)) present = 1;
        if (!present && nkeep < PREFS_MAX_USERS) keep[nkeep++] = p->users[m];
    }
    p->nusers = 0;
    if (all_default && nkeep == 0) return 0; /* default behaviour needs no user= lines */
    for (i = 0; i < n && p->nusers < PREFS_MAX_USERS; i++) {
        if (!rows[i].enabled) continue;
        scopy(p->users[p->nusers].nick, sizeof p->users[0].nick, rows[i].nick);
        scopy(p->users[p->nusers].alias, sizeof p->users[0].alias, rows[i].alias);
        p->nusers++;
    }
    for (i = 0; i < nkeep && p->nusers < PREFS_MAX_USERS; i++) p->users[p->nusers++] = keep[i];
    return 0;
}
