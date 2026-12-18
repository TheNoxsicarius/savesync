#include "settings_ui.h"

#include <ctype.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "prefs.h"

#define W 78 /* keep clear of column 80: the console wraps there and inserts a blank line */
#define C_SEL "\x1b[36m"
#define C_WARN "\x1b[33m"
#define C_ERR "\x1b[31m"
#define C_OK "\x1b[32m"
#define C_OFF "\x1b[0m"

/* ---- tiny string builder / helpers --------------------------------------- */
typedef struct { char b[7168]; size_t n; } sb_t;

static void sb_cat(sb_t *s, const char *fmt, ...) {
    va_list ap;
    int k;
    if (s->n >= sizeof s->b - 1) return;
    va_start(ap, fmt);
    k = vsnprintf(s->b + s->n, sizeof s->b - s->n, fmt, ap);
    va_end(ap);
    if (k < 0) return;
    s->n += (size_t)k;
    if (s->n > sizeof s->b - 1) s->n = sizeof s->b - 1;
}

static void present(const sui_platform *pf, const sb_t *s) {
    pf->clear(pf->user);
    pf->puts(pf->user, s->b);
    pf->flush(pf->user);
}

/* Names come from the system (any language) and the console font is ASCII only:
 * show other bytes as '?', and never let a name inject terminal escape codes. */
static void ascii_only(char *dst, size_t n, const char *src) {
    size_t i = 0;
    int in_multibyte = 0;
    for (; *src && i + 1 < n; src++) {
        unsigned char c = (unsigned char)*src;
        if (c >= 0x80) {
            if (!in_multibyte) dst[i++] = '?';
            in_multibyte = 1;
        } else {
            in_multibyte = 0;
            dst[i++] = (c < 32 || c == 127) ? '?' : (char)c;
        }
    }
    dst[i] = 0;
}

static void rule(sb_t *s) {
    int i;
    for (i = 0; i < W; i++) sb_cat(s, "-");
    sb_cat(s, "\n");
}

/* "> Label ........... value" */
static void row_line(sb_t *s, int selected, const char *label, const char *value) {
    char v[64], lab[40];
    int len, dots;
    if (!value[0]) { /* an action, not a setting: just the label */
        if (selected) sb_cat(s, C_SEL);
        sb_cat(s, "%c %s%s\n", selected ? '>' : ' ', label, selected ? C_OFF : "");
        return;
    }
    ascii_only(v, sizeof v, value);
    snprintf(lab, sizeof lab, "%s", label);
    len = (int)strlen(lab);
    dots = 30 - len;
    if (dots < 1) dots = 1;
    if (selected) sb_cat(s, C_SEL);
    sb_cat(s, "%c %s ", selected ? '>' : ' ', lab);
    while (dots-- > 0) sb_cat(s, ".");
    sb_cat(s, " %s", v);
    if (selected) sb_cat(s, C_OFF);
    sb_cat(s, "\n");
}

typedef enum { MSG_NONE, MSG_OK, MSG_WARN, MSG_ERR } msg_kind;

static void put_msg(sb_t *s, msg_kind k, const char *text) {
    char t[200];
    if (k == MSG_NONE || !text[0]) { sb_cat(s, "\n"); return; }
    ascii_only(t, sizeof t, text);
    sb_cat(s, "%s%.*s" C_OFF "\n", k == MSG_OK ? C_OK : k == MSG_WARN ? C_WARN : C_ERR, W - 1, t);
}

static void trim_in_place(char *s) {
    size_t l = strlen(s), a = 0;
    while (l > 0 && isspace((unsigned char)s[l - 1])) s[--l] = 0;
    while (s[a] && isspace((unsigned char)s[a])) a++;
    if (a) memmove(s, s + a, strlen(s + a) + 1);
}

static char *fmt_dup(const char *s) { return s ? strdup(s) : NULL; }

/* ---- shared prompts ------------------------------------------------------ */
void sui_wait_continue(const sui_platform *pf) {
    pf->puts(pf->user, "\n(A) Back to the menu\n");
    pf->flush(pf->user);
    for (;;) {
        sui_event e = pf->wait_event(pf->user);
        if (e == SUI_A || e == SUI_B || e == SUI_QUIT) return;
    }
}

static void fmt_size(char *out, size_t n, unsigned long long b) {
    if (b < 10240ULL) snprintf(out, n, "%llu bytes", b);
    else if (b < 1024ULL * 1024) snprintf(out, n, "%llu.%llu KB", b / 1024, (b * 10 / 1024) % 10);
    else snprintf(out, n, "%llu.%llu MB", b / (1024ULL * 1024), (b * 10 / (1024ULL * 1024)) % 10);
}

ss_action sui_ask_conflict(const sui_platform *pf, const char *label, ss_manifest *local, ss_manifest *hub) {
    sb_t s = {{0}, 0};
    char lb[48], hb[48], when[40] = "unknown time", name[80], dev[80];
    unsigned long long lbytes = 0, hbytes = 0;
    size_t i;

    for (i = 0; i < local->n; i++) lbytes += local->e[i].size;
    for (i = 0; i < hub->n; i++) hbytes += hub->e[i].size;
    fmt_size(lb, sizeof lb, lbytes);
    fmt_size(hb, sizeof hb, hbytes);
    if (hub->updated > 0) {
        time_t t = (time_t)hub->updated;
        struct tm *tm = gmtime(&t);
        if (tm) strftime(when, sizeof when, "%Y-%m-%d %H:%M UTC", tm);
    }
    ascii_only(name, sizeof name, label);
    ascii_only(dev, sizeof dev, hub->device[0] ? hub->device : "?");

    sb_cat(&s, "\n" C_WARN "CONFLICT: %.60s" C_OFF "\n", name);
    sb_cat(&s, "This console and the hub both changed this save since the last sync.\n");
    sb_cat(&s, "  This console: %u file(s), %s\n", (unsigned)local->n, lb);
    sb_cat(&s, "  Hub: version %u, %u file(s), %s\n", (unsigned)hub->version, (unsigned)hub->n, hb);
    sb_cat(&s, "       changed by %.30s, %s\n", dev, when);
    sb_cat(&s, "(A) Use the hub's save (this console's is backed up first)\n");
    sb_cat(&s, "(Y) Keep this console's save (the hub keeps the other in its history)\n");
    sb_cat(&s, "(B) Skip for now\n");
    pf->puts(pf->user, s.b);
    pf->flush(pf->user);
    for (;;) {
        sui_event e = pf->wait_event(pf->user);
        if (e == SUI_A) return SS_PULL;
        if (e == SUI_Y) return SS_PUSH;
        if (e == SUI_B || e == SUI_QUIT) return SS_NOTHING;
    }
}

/* ---- settings ------------------------------------------------------------ */
typedef enum {
    R_HOST, R_PORT, R_TOKEN, R_DEVICE, R_TEST,
    R_POLICY, R_BACKUPS, R_PROFILES, R_GAMES,
    R_INTERVAL, R_BOOT, R_EXIT, R_COUNT
} row_t;

static const char *row_label[R_COUNT] = {
    "Hub address", "Hub port", "Hub token", "This console's name", "Test connection",
    "When both sides changed", "Local backups kept", "Profiles", "Games",
    "Check the hub every", "Wait after boot", "Wait after a game closes"};

static const char *row_hint[R_COUNT] = {
    "The IP address (or name) of the computer running the hub.",
    "The port the hub listens on. 8484 unless you changed it.",
    "The shared secret. Must match the hub's token exactly.",
    "A name for THIS console. Every console you sync needs a different one.",
    "Checks the hub with the values above (works before saving).",
    "Ask: you choose each time.  Hub: take the hub's.  Console: keep this one's.",
    "Copies of a save kept before it gets overwritten by a download.",
    "Which profiles sync, and the shared name that links them across consoles.",
    "Which games sync. By default every game with a save does.",
    "Background module: how often to look for saves uploaded by other consoles.",
    "Background module: wait this long after startup before the first sync.",
    "Background module: wait this long after you close a game before syncing it."};

static const int INTERVALS[] = {0, 1, 2, 3, 5, 10, 15, 30, 60, 120, 240, 720, 1440};
static const int BOOTS[] = {0, 15, 30, 60, 120, 300, 600};
static const int EXITS[] = {1, 3, 5, 10, 20, 30, 60, 120};
static const int KEEPS[] = {1, 2, 3, 4, 5, 7, 10, 15, 20, 30, 50};
#define COUNT_OF(a) ((int)(sizeof a / sizeof a[0]))

static int step_in(const int *list, int n, int cur, int dir) {
    int i;
    if (dir > 0) { for (i = 0; i < n; i++) if (list[i] > cur) return list[i]; return list[n - 1]; }
    for (i = n - 1; i >= 0; i--) if (list[i] < cur) return list[i];
    return list[0];
}

typedef struct {
    const sui_platform *pf;
    const char *path;
    prefs_t cur, orig;
    char *old_text;
    int load_failed;
    int sel;
    int saved_any;
    msg_kind mk;
    char msg[200];
} sctx;

static void setmsg(sctx *c, msg_kind k, const char *fmt, ...) {
    va_list ap;
    c->mk = k;
    va_start(ap, fmt);
    vsnprintf(c->msg, sizeof c->msg, fmt, ap);
    va_end(ap);
}

static void fmt_minutes(char *o, size_t n, int m) {
    if (m == 0) snprintf(o, n, "Off");
    else if (m >= 120 && m % 60 == 0) snprintf(o, n, "%d hours", m / 60);
    else snprintf(o, n, "%d minute%s", m, m == 1 ? "" : "s");
}

static void row_value(const sctx *c, int r, char *o, size_t n) {
    const prefs_t *p = &c->cur;
    switch (r) {
    case R_HOST: snprintf(o, n, "%s", p->host[0] ? p->host : "(not set)"); break;
    case R_PORT: snprintf(o, n, "%s", p->port); break;
    case R_TOKEN:
        if (p->token[0]) snprintf(o, n, "%s (%u characters)", "******", (unsigned)strlen(p->token));
        else snprintf(o, n, "(none)");
        break;
    case R_DEVICE: snprintf(o, n, "%s", p->device[0] ? p->device : "(not set)"); break;
    case R_TEST: o[0] = 0; break;
    case R_POLICY:
        snprintf(o, n, "%s", p->policy == PREFS_POL_ASK ? "Ask me" : p->policy == PREFS_POL_HUB ? "Use the hub's" : "Keep this console's");
        break;
    case R_BACKUPS: snprintf(o, n, "%d", p->keep_backups); break;
    case R_PROFILES:
        if (p->nusers == 0) snprintf(o, n, "All profiles");
        else snprintf(o, n, "%d chosen", p->nusers);
        break;
    case R_GAMES:
        if (p->ntitles > 0) snprintf(o, n, "Only %d chosen", p->ntitles);
        else if (p->nexcl > 0) snprintf(o, n, "All except %d", p->nexcl);
        else snprintf(o, n, "All games");
        break;
    case R_INTERVAL: fmt_minutes(o, n, p->interval_min); break;
    case R_BOOT: snprintf(o, n, "%d second%s", p->boot_delay_s, p->boot_delay_s == 1 ? "" : "s"); break;
    default: snprintf(o, n, "%d second%s", p->exit_delay_s, p->exit_delay_s == 1 ? "" : "s"); break;
    }
}

static void draw_settings(sctx *c) {
    sb_t s = {{0}, 0};
    prefs_t tmp;
    int r;
    char v[96];
    int dirty = !prefs_equal(&c->cur, &c->orig);
    (void)tmp;

    sb_cat(&s, "SaveSync - Settings%s\n", dirty ? "                                        " C_WARN "* unsaved changes" C_OFF : "");
    rule(&s);
    for (r = 0; r < R_COUNT; r++) {
        if (r == R_HOST) sb_cat(&s, "Hub\n");
        if (r == R_POLICY) sb_cat(&s, "\nSyncing\n");
        if (r == R_INTERVAL) sb_cat(&s, "\nBackground module\n");
        row_value(c, r, v, sizeof v);
        row_line(&s, r == c->sel, row_label[r], v);
    }
    sb_cat(&s, "\n");
    rule(&s);
    sb_cat(&s, "%s\n", row_hint[c->sel]);
    put_msg(&s, c->mk, c->msg);
    sb_cat(&s, "\n(A) Edit  (D-Pad Left/Right) Change  (Y) Default  (+) Save  (B) Back\n");
    present(c->pf, &s);
}

static int load(sctx *c) {
    char *text = NULL, *copy;
    size_t len = 0;
    char err[160] = "";
    prefs_defaults(&c->cur);
    c->old_text = NULL;
    c->load_failed = 0;
    if (ss_file_exists(c->path) && ss_read_file(c->path, &text, &len) == SS_OK) {
        c->old_text = text;
        copy = fmt_dup(text);
        if (copy && prefs_parse(copy, &c->cur, 0, err, sizeof err) != 0) {
            c->load_failed = 1;
            prefs_defaults(&c->cur);
            setmsg(c, MSG_ERR, "config.ini has a problem (%s). Saving will replace it (a .bak copy is kept).", err);
        }
        free(copy);
    }
    c->orig = c->cur;
    return 0;
}

static void edit_text(sctx *c, int r) {
    char out[160], err[100] = "";
    const char *header, *initial;
    sui_kbd_kind kind = SUI_KBD_TEXT;
    int maxlen, rc;
    switch (r) {
    case R_HOST: header = "Hub address (IP address or name)"; initial = c->cur.host; maxlen = 127; break;
    case R_PORT: header = "Hub port"; initial = c->cur.port; maxlen = 5; kind = SUI_KBD_NUMBER; break;
    case R_TOKEN: header = "Hub token (shared secret)"; initial = c->cur.token; maxlen = 127; break;
    default: header = "This console's name (letters, digits, . _ -)"; initial = c->cur.device; maxlen = 64; break;
    }
    out[0] = 0;
    rc = c->pf->text_input(c->pf->user, header, initial, kind, maxlen, out, sizeof out);
    if (rc > 0) return; /* cancelled */
    if (rc < 0) {
        setmsg(c, MSG_ERR, "The on-screen keyboard isn't available. Edit /config/savesync/config.ini on the SD card instead.");
        return;
    }
    trim_in_place(out);
    switch (r) {
    case R_HOST: if (prefs_check_host(out, err, sizeof err)) goto bad; snprintf(c->cur.host, sizeof c->cur.host, "%.127s", out); break;
    case R_PORT: if (prefs_check_port(out, err, sizeof err)) goto bad; snprintf(c->cur.port, sizeof c->cur.port, "%.7s", out); break;
    case R_TOKEN: if (prefs_check_token(out, err, sizeof err)) goto bad; snprintf(c->cur.token, sizeof c->cur.token, "%.127s", out); break;
    default: if (prefs_check_device(out, err, sizeof err)) goto bad; snprintf(c->cur.device, sizeof c->cur.device, "%.64s", out); break;
    }
    c->mk = MSG_NONE;
    return;
bad:
    setmsg(c, MSG_ERR, "Not changed: %s", err);
}

static int *num_field(sctx *c, int r) {
    switch (r) {
    case R_BACKUPS: return &c->cur.keep_backups;
    case R_INTERVAL: return &c->cur.interval_min;
    case R_BOOT: return &c->cur.boot_delay_s;
    case R_EXIT: return &c->cur.exit_delay_s;
    default: return NULL;
    }
}

static void num_range(int r, int *lo, int *hi) {
    switch (r) {
    case R_BACKUPS: *lo = 1; *hi = 50; break;
    case R_INTERVAL: *lo = 0; *hi = 1440; break;
    case R_BOOT: *lo = 0; *hi = 3600; break;
    default: *lo = 1; *hi = 600; break;
    }
}

static void edit_number(sctx *c, int r) {
    char out[32], init[16];
    int *f = num_field(c, r), lo, hi, rc;
    long v = 0;
    size_t i;
    num_range(r, &lo, &hi);
    snprintf(init, sizeof init, "%d", *f);
    out[0] = 0;
    rc = c->pf->text_input(c->pf->user, row_label[r], init, SUI_KBD_NUMBER, 5, out, sizeof out);
    if (rc > 0) return;
    if (rc < 0) { setmsg(c, MSG_ERR, "The on-screen keyboard isn't available. Use (D-Pad Left/Right) to change this value."); return; }
    trim_in_place(out);
    if (!out[0]) { setmsg(c, MSG_ERR, "Not changed: enter a number"); return; }
    for (i = 0; out[i]; i++) {
        if (!isdigit((unsigned char)out[i])) { setmsg(c, MSG_ERR, "Not changed: digits only"); return; }
        v = v * 10 + (out[i] - '0');
        if (v > 100000) break;
    }
    if (v < lo || v > hi) { setmsg(c, MSG_ERR, "Not changed: must be %d to %d", lo, hi); return; }
    *f = (int)v;
    c->mk = MSG_NONE;
}

static void change(sctx *c, int r, int dir) {
    c->mk = MSG_NONE;
    switch (r) {
    case R_POLICY: c->cur.policy = (c->cur.policy + (dir > 0 ? 1 : 2)) % 3; break;
    case R_BACKUPS: c->cur.keep_backups = step_in(KEEPS, COUNT_OF(KEEPS), c->cur.keep_backups, dir); break;
    case R_INTERVAL: c->cur.interval_min = step_in(INTERVALS, COUNT_OF(INTERVALS), c->cur.interval_min, dir); break;
    case R_BOOT: c->cur.boot_delay_s = step_in(BOOTS, COUNT_OF(BOOTS), c->cur.boot_delay_s, dir); break;
    case R_EXIT: c->cur.exit_delay_s = step_in(EXITS, COUNT_OF(EXITS), c->cur.exit_delay_s, dir); break;
    default: break;
    }
}

static void reset_default(sctx *c, int r) {
    c->mk = MSG_NONE;
    switch (r) {
    case R_PORT: snprintf(c->cur.port, sizeof c->cur.port, "%s", PREFS_DEF_PORT); break;
    case R_TOKEN: c->cur.token[0] = 0; break;
    case R_POLICY: c->cur.policy = PREFS_POL_ASK; break;
    case R_BACKUPS: c->cur.keep_backups = PREFS_DEF_KEEP; break;
    case R_INTERVAL: c->cur.interval_min = PREFS_DEF_INTERVAL; break;
    case R_BOOT: c->cur.boot_delay_s = PREFS_DEF_BOOT; break;
    case R_EXIT: c->cur.exit_delay_s = PREFS_DEF_EXIT; break;
    case R_PROFILES: c->cur.nusers = 0; break;
    case R_GAMES: c->cur.nexcl = 0; c->cur.ntitles = 0; break;
    default: setmsg(c, MSG_WARN, "%s has no default: it depends on your setup.", row_label[r]); break;
    }
}

static void do_test(sctx *c) {
    char err[100], res[240];
    int rc;
    if (prefs_check_host(c->cur.host, err, sizeof err) || prefs_check_port(c->cur.port, err, sizeof err)) {
        setmsg(c, MSG_ERR, "Set the hub address and port first (%s)", err);
        return;
    }
    setmsg(c, MSG_WARN, "Testing %s:%s ...", c->cur.host, c->cur.port);
    draw_settings(c);
    rc = c->pf->test_connection(c->pf->user, c->cur.host, c->cur.port, c->cur.token, res, sizeof res);
    setmsg(c, rc == 0 ? MSG_OK : MSG_ERR, "%s", res);
}

static void parent_dir(const char *path, char *out, size_t n) {
    char *slash;
    snprintf(out, n, "%s", path);
    slash = strrchr(out, '/');
    if (slash) *slash = 0;
}

static int do_save(sctx *c) {
    char err[120], dir[256], bak[300], *text;
    if (prefs_validate(&c->cur, err, sizeof err) != 0) {
        c->sel = prefs_check_host(c->cur.host, NULL, 0) ? R_HOST :
                 prefs_check_port(c->cur.port, NULL, 0) ? R_PORT :
                 prefs_check_device(c->cur.device, NULL, 0) ? R_DEVICE :
                 prefs_check_token(c->cur.token, NULL, 0) ? R_TOKEN : c->sel;
        setmsg(c, MSG_ERR, "Can't save yet: %s", err);
        return -1;
    }
    text = prefs_render(c->load_failed ? NULL : c->old_text, &c->cur);
    if (!text) { setmsg(c, MSG_ERR, "Out of memory."); return -1; }
    parent_dir(c->path, dir, sizeof dir);
    ss_mkdirs(dir);
    if (c->load_failed && ss_file_exists(c->path)) {
        snprintf(bak, sizeof bak, "%s.bak", c->path);
        ss_copy_file(c->path, bak);
    }
    if (ss_write_file_atomic(c->path, text, strlen(text)) != SS_OK) {
        free(text);
        setmsg(c, MSG_ERR, "Couldn't write %s (is the SD card locked or full?)", c->path);
        return -1;
    }
    free(c->old_text);
    c->old_text = text;
    c->load_failed = 0;
    c->orig = c->cur;
    c->saved_any = 1;
    setmsg(c, MSG_OK, "Saved. The background module picks changes up on its own.");
    return 0;
}

/* returns 1 to leave, 0 to keep editing */
static int confirm_leave(sctx *c) {
    sb_t s = {{0}, 0};
    sb_cat(&s, "SaveSync - Settings\n");
    rule(&s);
    sb_cat(&s, "\n" C_WARN "You have unsaved changes." C_OFF "\n\n");
    sb_cat(&s, "(A) Save and leave\n(X) Leave without saving\n(B) Keep editing\n");
    present(c->pf, &s);
    for (;;) {
        sui_event e = c->pf->wait_event(c->pf->user);
        if (e == SUI_A) return do_save(c) == 0;
        if (e == SUI_X || e == SUI_QUIT) return 1;
        if (e == SUI_B) return 0;
    }
}

/* ---- profiles ------------------------------------------------------------ */
static void screen_profiles(sctx *c) {
    char nicks[PREFS_MAX_USERS][40];
    prefs_profile rows[PREFS_MAX_USERS];
    int n, sel = 0, i;
    msg_kind mk = MSG_NONE;
    char msg[160] = "";

    n = c->pf->list_profiles ? c->pf->list_profiles(c->pf->user, nicks, PREFS_MAX_USERS) : -1;
    if (n <= 0) {
        setmsg(c, MSG_ERR, "Couldn't read this console's profiles.");
        return;
    }
    prefs_profiles_get(&c->cur, (const char (*)[40])nicks, n, rows);

    for (;;) {
        sb_t s = {{0}, 0};
        sui_event e;
        sb_cat(&s, "SaveSync - Settings - Profiles\n");
        rule(&s);
        sb_cat(&s, "Choose which profiles sync. The shared name links a profile to the same\n");
        sb_cat(&s, "person's profile on your other consoles (same shared name = same saves).\n\n");
        for (i = 0; i < n; i++) {
            char line[96], nick[48];
            ascii_only(nick, sizeof nick, rows[i].nick);
            snprintf(line, sizeof line, "[%c] %-24.24s shared name: %s", rows[i].enabled ? 'x' : ' ', nick,
                     rows[i].enabled ? rows[i].alias : "-");
            if (i == sel) sb_cat(&s, C_SEL "> %s" C_OFF "\n", line);
            else sb_cat(&s, "  %s\n", line);
        }
        sb_cat(&s, "\n");
        rule(&s);
        put_msg(&s, mk, msg);
        sb_cat(&s, "\n(A) Sync on/off  (Y) Rename  (X) Reset name  (B) Done\n");
        present(c->pf, &s);

        e = c->pf->wait_event(c->pf->user);
        mk = MSG_NONE;
        if (e == SUI_UP && sel > 0) sel--;
        else if (e == SUI_DOWN && sel < n - 1) sel++;
        else if (e == SUI_A) {
            int on = 0;
            for (i = 0; i < n; i++) on += rows[i].enabled;
            if (rows[sel].enabled && on == 1) { mk = MSG_ERR; snprintf(msg, sizeof msg, "At least one profile has to sync."); }
            else rows[sel].enabled = !rows[sel].enabled;
        } else if (e == SUI_X) {
            prefs_alias_from(rows[sel].nick, rows[sel].alias, sizeof rows[sel].alias);
        } else if (e == SUI_Y) {
            char out[96];
            int rc = c->pf->text_input(c->pf->user, "Shared name for this profile", rows[sel].alias,
                                       SUI_KBD_TEXT, 47, out, sizeof out);
            if (rc < 0) { mk = MSG_ERR; snprintf(msg, sizeof msg, "The on-screen keyboard isn't available."); }
            else if (rc == 0) {
                trim_in_place(out);
                if (!out[0]) { mk = MSG_ERR; snprintf(msg, sizeof msg, "Not changed: a shared name can't be empty."); }
                else {
                    prefs_alias_from(out, rows[sel].alias, sizeof rows[sel].alias);
                    mk = MSG_OK;
                    snprintf(msg, sizeof msg, "Shared name set to \"%s\" (lowercase letters, digits . _ - only).", rows[sel].alias);
                }
            }
        } else if (e == SUI_B || e == SUI_QUIT) {
            prefs_profiles_apply(&c->cur, rows, n);
            c->mk = MSG_NONE;
            return;
        }
    }
}

/* ---- games --------------------------------------------------------------- */
#define MAX_GAMES 256
#define PAGE 28

static void screen_games(sctx *c) {
    app_game *g = (app_game *)malloc(sizeof *g * MAX_GAMES);
    unsigned err = 0;
    int n, sel = 0, top = 0, i;
    msg_kind mk = MSG_NONE;
    char msg[160] = "";

    if (!g) { setmsg(c, MSG_ERR, "Out of memory."); return; }
    n = c->pf->list_games ? c->pf->list_games(c->pf->user, g, MAX_GAMES, &err) : -1;
    if (n < 0) {
        setmsg(c, MSG_ERR, "Couldn't list this console's saves (0x%X). Edit 'title =' / 'exclude =' lines in config.ini instead.", err);
        free(g);
        return;
    }
    if (n == 0) { setmsg(c, MSG_WARN, "No games with saves were found on this console."); free(g); return; }

    for (;;) {
        sb_t s = {{0}, 0};
        sui_event e;
        int on = 0;
        for (i = 0; i < n; i++) on += prefs_game_enabled(&c->cur, g[i].tid);
        if (sel < top) top = sel;
        if (sel >= top + PAGE) top = sel - PAGE + 1;

        sb_cat(&s, "SaveSync - Settings - Games              %d of %d synced\n", on, n);
        rule(&s);
        if (c->cur.ntitles > 0)
            sb_cat(&s, C_WARN "Only the games checked below sync (config.ini has a 'title =' list)." C_OFF "\n");
        for (i = top; i < n && i < top + PAGE; i++) {
            char nm[96];
            ascii_only(nm, sizeof nm, g[i].name);
            if (i == sel) sb_cat(&s, C_SEL "> [%c] %-.66s" C_OFF "\n", prefs_game_enabled(&c->cur, g[i].tid) ? 'x' : ' ', nm);
            else sb_cat(&s, "  [%c] %-.66s\n", prefs_game_enabled(&c->cur, g[i].tid) ? 'x' : ' ', nm);
        }
        if (n > PAGE) sb_cat(&s, "  (%d-%d of %d)\n", top + 1, (top + PAGE < n ? top + PAGE : n), n);
        rule(&s);
        put_msg(&s, mk, msg);
        sb_cat(&s, "\n(A) Toggle  (X) All on  (Y) All off  (L)/(R) Page  (B) Done\n");
        present(c->pf, &s);

        e = c->pf->wait_event(c->pf->user);
        mk = MSG_NONE;
        if (e == SUI_UP && sel > 0) sel--;
        else if (e == SUI_DOWN && sel < n - 1) sel++;
        else if (e == SUI_L || e == SUI_ZL) sel = sel - PAGE < 0 ? 0 : sel - PAGE;
        else if (e == SUI_R || e == SUI_ZR) sel = sel + PAGE > n - 1 ? n - 1 : sel + PAGE;
        else if (e == SUI_A) {
            int want = !prefs_game_enabled(&c->cur, g[sel].tid);
            prefs_set_game(&c->cur, g[sel].tid, g[sel].name, want);
            if (prefs_game_enabled(&c->cur, g[sel].tid) != want) {
                mk = MSG_ERR;
                snprintf(msg, sizeof msg, "Too many entries in config.ini (limit %d). Turn some back on first.", PREFS_MAX_EXCL);
            }
        } else if (e == SUI_X || e == SUI_Y) {
            int want = e == SUI_X, failed = 0;
            for (i = 0; i < n; i++) {
                prefs_set_game(&c->cur, g[i].tid, g[i].name, want);
                if (prefs_game_enabled(&c->cur, g[i].tid) != want) failed++;
            }
            if (failed) { mk = MSG_ERR; snprintf(msg, sizeof msg, "%d game(s) couldn't be changed: config.ini entry limit reached.", failed); }
        } else if (e == SUI_B || e == SUI_QUIT) {
            c->mk = MSG_NONE;
            free(g);
            return;
        }
    }
}

int sui_settings(const sui_platform *pf, const char *config_path) {
    sctx c;
    int saved;
    memset(&c, 0, sizeof c);
    c.pf = pf;
    c.path = config_path;
    load(&c);
    if (!c.load_failed && (!c.cur.host[0] || !c.cur.device[0]))
        setmsg(&c, MSG_WARN, "Not set up yet: fill in the hub address and a name for this console.");

    for (;;) {
        sui_event e;
        draw_settings(&c);
        e = pf->wait_event(pf->user);
        if (e == SUI_UP) { if (c.sel > 0) c.sel--; c.mk = c.mk == MSG_ERR ? MSG_NONE : c.mk; }
        else if (e == SUI_DOWN) { if (c.sel < R_COUNT - 1) c.sel++; c.mk = c.mk == MSG_ERR ? MSG_NONE : c.mk; }
        else if (e == SUI_LEFT) change(&c, c.sel, -1);
        else if (e == SUI_RIGHT) change(&c, c.sel, +1);
        else if (e == SUI_Y) reset_default(&c, c.sel);
        else if (e == SUI_A) {
            switch (c.sel) {
            case R_HOST: case R_PORT: case R_TOKEN: case R_DEVICE: edit_text(&c, c.sel); break;
            case R_TEST: do_test(&c); break;
            case R_POLICY: change(&c, c.sel, +1); break;
            case R_PROFILES: screen_profiles(&c); break;
            case R_GAMES: screen_games(&c); break;
            default: edit_number(&c, c.sel); break;
            }
        } else if (e == SUI_PLUS) do_save(&c);
        else if (e == SUI_B) {
            if (prefs_equal(&c.cur, &c.orig) || confirm_leave(&c)) break;
        } else if (e == SUI_QUIT) break;
    }
    saved = c.saved_any;
    free(c.old_text);
    return saved;
}

/* ---- home ---------------------------------------------------------------- */
void sui_home(const sui_platform *pf, const char *title, const char *config_path) {
    int sel = 0;
    msg_kind mk = MSG_NONE;
    char msg[200] = "";

    for (;;) {
        sb_t s = {{0}, 0};
        char *text = NULL, summary[160] = "", err[160] = "";
        size_t len;
        int configured = 0;
        sui_event e;
        static const char *items[3] = {"Sync now", "Settings", "Quit"};
        int i;

        if (ss_file_exists(config_path) && ss_read_file(config_path, &text, &len) == SS_OK) {
            prefs_t p;
            char *copy = fmt_dup(text);
            if (copy && prefs_parse(copy, &p, 1, err, sizeof err) == 0) {
                configured = 1;
                snprintf(summary, sizeof summary, "Hub: %.60s:%.8s     This console: %.40s", p.host, p.port, p.device);
            } else {
                snprintf(summary, sizeof summary, "Settings need attention: %.100s", err);
            }
            free(copy);
            free(text);
        } else {
            snprintf(summary, sizeof summary, "Not set up yet. Open Settings to enter your hub's address.");
        }

        sb_cat(&s, "%s\n", title);
        rule(&s);
        {
            char sm[170];
            ascii_only(sm, sizeof sm, summary);
            sb_cat(&s, "%s%.*s%s\n\n", configured ? "" : C_WARN, W, sm, configured ? "" : C_OFF);
        }
        for (i = 0; i < 3; i++) {
            if (i == sel) sb_cat(&s, C_SEL "> %s" C_OFF "\n", items[i]);
            else sb_cat(&s, "  %s\n", items[i]);
        }
        sb_cat(&s, "\n");
        rule(&s);
        put_msg(&s, mk, msg);
        sb_cat(&s, "\n(A) Select  (+) Quit\n");
        present(pf, &s);

        e = pf->wait_event(pf->user);
        mk = MSG_NONE;
        if (e == SUI_UP && sel > 0) sel--;
        else if (e == SUI_DOWN && sel < 2) sel++;
        else if (e == SUI_PLUS || e == SUI_QUIT) return;
        else if (e == SUI_A) {
            if (sel == 0) {
                if (!configured) { mk = MSG_ERR; snprintf(msg, sizeof msg, "Set up the hub in Settings first."); }
                else {
                    pf->clear(pf->user);
                    pf->run_sync(pf->user);
                    sui_wait_continue(pf);
                }
            } else if (sel == 1) sui_settings(pf, config_path);
            else return;
        }
    }
}
