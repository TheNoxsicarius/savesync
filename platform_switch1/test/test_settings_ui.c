#define _POSIX_C_SOURCE 200809L
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "prefs.h"
#include "settings_ui.h"

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("  FAIL line %d: %s\n", __LINE__, #c); } } while (0)
#define SECTION(n) printf("- %s\n", n)

/* ---- scripted fake console -------------------------------------------------- */
typedef struct {
    sui_event ev[1024]; int nev, pos, exhausted;
    struct { int rc; char text[160]; } kb[64]; int nkb, kbpos;
    char last_header[100], last_initial[160]; sui_kbd_kind last_kind; int last_maxlen, kb_calls;
    char cur[16384];            /* text since last clear */
    char screen[16384];         /* last flushed frame, ANSI stripped */
    char at_end[16384];         /* the frame on screen when the script ran out of button presses */
    int frames;
    char profiles[8][40]; int nprofiles;
    app_game games[300]; int ngames; int games_rc; unsigned games_err;
    int test_rc; char test_msg[200]; char test_host[128], test_port[16], test_token[128];
    int syncs;
    char path[300];
} T;

/* layout problems, accumulated over every scenario */
static int g_bad_width, g_bad_rows, g_bad_chars, g_esc_leak;
static char g_first_bad[4096], g_first_bad_why[80];

static const char *view(T *t) { return t->exhausted ? t->at_end : t->screen; }

static void strip_ansi(char *dst, const char *src) {
    while (*src) {
        if (*src == 0x1b && src[1] == '[') { src += 2; while (*src && *src != 'm') src++; if (*src) src++; }
        else *dst++ = *src++;
    }
    *dst = 0;
}

static void t_clear(void *u) { ((T *)u)->cur[0] = 0; }
static void t_puts(void *u, const char *s) { T *t = u; strncat(t->cur, s, sizeof t->cur - strlen(t->cur) - 1); }
static void t_flush(void *u) {
    T *t = u;
    const char *p;
    int rows = 0, col = 0;
    strip_ansi(t->screen, t->cur);
    t->frames++;
    for (p = t->screen; *p; p++) {
        unsigned char ch = (unsigned char)*p;
        if (ch >= 0x80 || (ch < 32 && ch != '\n')) g_bad_chars++;
        if (ch == '\n') { rows++; col = 0; } else if (++col > 78) g_bad_width++;
    }
    if (rows > 44) g_bad_rows++;
    if ((g_bad_width || g_bad_rows || g_bad_chars) && !g_first_bad[0]) {
        snprintf(g_first_bad_why, sizeof g_first_bad_why, "width=%d rows=%d chars=%d", g_bad_width, g_bad_rows, g_bad_chars);
        snprintf(g_first_bad, sizeof g_first_bad, "%.4000s", t->screen);
    }
    if (strchr(t->screen, 0x1b)) g_esc_leak++;
}
static sui_event t_wait(void *u) {
    T *t = u;
    if (t->pos >= t->nev) {
        if (!t->exhausted) memcpy(t->at_end, t->screen, sizeof t->at_end);
        t->exhausted = 1;
        return SUI_QUIT;
    }
    return t->ev[t->pos++];
}
static int t_text(void *u, const char *header, const char *initial, sui_kbd_kind kind, int maxlen, char *out, size_t outsz) {
    T *t = u;
    t->kb_calls++;
    snprintf(t->last_header, sizeof t->last_header, "%s", header);
    snprintf(t->last_initial, sizeof t->last_initial, "%s", initial);
    t->last_kind = kind; t->last_maxlen = maxlen;
    if (t->kbpos >= t->nkb) return 1;
    snprintf(out, outsz, "%s", t->kb[t->kbpos].text);
    return t->kb[t->kbpos++].rc;
}
static int t_profiles(void *u, char (*nicks)[40], int max) {
    T *t = u; int i;
    for (i = 0; i < t->nprofiles && i < max; i++) snprintf(nicks[i], 40, "%s", t->profiles[i]);
    return t->nprofiles;
}
static int t_games(void *u, app_game *out, int max, unsigned *err) {
    T *t = u;
    if (t->games_rc < 0) { *err = t->games_err; return -1; }
    memcpy(out, t->games, sizeof *out * (size_t)(t->ngames < max ? t->ngames : max));
    return t->ngames;
}
static int t_test(void *u, const char *h, const char *p, const char *k, char *m, size_t n) {
    T *t = u;
    snprintf(t->test_host, sizeof t->test_host, "%s", h);
    snprintf(t->test_port, sizeof t->test_port, "%s", p);
    snprintf(t->test_token, sizeof t->test_token, "%s", k);
    snprintf(m, n, "%s", t->test_msg);
    return t->test_rc;
}
static void t_sync(void *u) { T *t = u; t->syncs++; t_puts(u, "...syncing...\n"); t_flush(u); }

static sui_platform plat(T *t) {
    sui_platform p;
    memset(&p, 0, sizeof p);
    p.user = t; p.clear = t_clear; p.puts = t_puts; p.flush = t_flush; p.wait_event = t_wait;
    p.text_input = t_text; p.list_profiles = t_profiles; p.list_games = t_games;
    p.test_connection = t_test; p.run_sync = t_sync;
    return p;
}

static void script(T *t, ...) {
    va_list ap; int e;
    va_start(ap, t);
    t->nev = t->pos = t->exhausted = 0;
    while ((e = va_arg(ap, int)) != SUI_NONE) t->ev[t->nev++] = (sui_event)e;
    va_end(ap);
}
static void kb(T *t, int rc, const char *text) {
    t->kb[t->nkb].rc = rc;
    snprintf(t->kb[t->nkb].text, sizeof t->kb[0].text, "%s", text);
    t->nkb++;
}
static void reset(T *t, const char *path) {
    memset(t, 0, sizeof *t);
    snprintf(t->path, sizeof t->path, "%s", path);
    unlink(path);
}
static void wr(const char *path, const char *text) { ss_write_file_atomic(path, text, strlen(text)); }
static char *slurp(const char *path) {
    char *b = NULL;
    if (ss_read_file(path, &b, NULL) != SS_OK) return NULL;
    return b;
}
static int load_strict(const char *path, prefs_t *p) {
    char *b = slurp(path), err[160];
    int rc;
    if (!b) return -1;
    rc = prefs_parse(b, p, 1, err, sizeof err);
    free(b);
    return rc;
}
#define U SUI_UP
#define D SUI_DOWN

int main(void) {
    char dir[] = "/tmp/sui-test-XXXXXX", path[300];
    T *t = (T *)calloc(1, sizeof *t);
    sui_platform pf;
    prefs_t p;
    char *txt;
    int saved;

    if (!mkdtemp(dir)) return 2;
    snprintf(path, sizeof path, "%s/config/savesync/config.ini", dir);   /* directory does not exist yet */

    SECTION("first run: nothing configured, fill it in with the keyboard, save");
    reset(t, path); pf = plat(t);
    kb(t, 0, "192.168.1.10"); kb(t, 0, "9000"); kb(t, 0, "s3cret"); kb(t, 0, "switch1-bedroom");
    script(t, SUI_A, D, SUI_A, D, SUI_A, D, SUI_A, SUI_PLUS, SUI_B, 0);
    saved = sui_settings(&pf, path);
    CHECK(saved == 1 && !t->exhausted);
    CHECK(load_strict(path, &p) == 0);
    CHECK(!strcmp(p.host, "192.168.1.10") && !strcmp(p.port, "9000") && !strcmp(p.token, "s3cret") && !strcmp(p.device, "switch1-bedroom"));
    CHECK(t->kb_calls == 4 && t->last_kind == SUI_KBD_TEXT && strstr(t->last_header, "console"));
    txt = slurp(path); CHECK(txt && strstr(txt, "host = 192.168.1.10") && !strstr(txt, "interval")); free(txt);

    SECTION("first run shows the setup hint, and the keyboard kinds are right");
    reset(t, path); pf = plat(t);
    script(t, SUI_B, 0);
    sui_settings(&pf, path);
    CHECK(strstr(view(t), "Hub address") != NULL);
    reset(t, path); pf = plat(t);
    script(t, SUI_A, 0);                                   /* first frame is drawn before the first event */
    sui_settings(&pf, path);
    CHECK(t->frames >= 1);
    reset(t, path); pf = plat(t);
    kb(t, 1, "");                                          /* cancel on the host keyboard */
    script(t, D, SUI_A, 0);
    sui_settings(&pf, path);
    CHECK(t->kb_calls == 1 && t->last_kind == SUI_KBD_NUMBER && t->last_maxlen == 5 && !strcmp(t->last_initial, "8484"));

    SECTION("bad input is refused with a reason and nothing changes");
    reset(t, path); pf = plat(t);
    kb(t, 0, "a b"); kb(t, 0, "99999"); kb(t, 0, "bad name!");
    script(t, SUI_A, 0);
    sui_settings(&pf, path);
    CHECK(strstr(view(t), "Not changed") != NULL);
    {   /* look at the frame right after the bad host (events exhausted -> QUIT leaves the screen as is) */
        CHECK(strstr(view(t), "(not set)") != NULL);        /* host still unset */
    }
    reset(t, path); pf = plat(t);
    kb(t, 0, "99999");
    script(t, D, SUI_A, 0);
    sui_settings(&pf, path);
    CHECK(strstr(view(t), "Port must be 1-65535") != NULL && strstr(view(t), "8484") != NULL);
    reset(t, path); pf = plat(t);
    kb(t, 0, "bad name!");
    script(t, D, D, D, SUI_A, 0);
    sui_settings(&pf, path);
    CHECK(strstr(view(t), "Letters, digits") != NULL);

    SECTION("keyboard unavailable: say how to edit by hand instead");
    reset(t, path); pf = plat(t);
    kb(t, -1, "");
    script(t, SUI_A, 0);
    sui_settings(&pf, path);
    CHECK(strstr(view(t), "keyboard isn't available") != NULL && strstr(view(t), "config.ini") != NULL);

    SECTION("can't save an incomplete config: says why and jumps to the field");
    reset(t, path); pf = plat(t);
    script(t, SUI_PLUS, 0);
    saved = sui_settings(&pf, path);
    CHECK(saved == 0 && !ss_file_exists(path));
    CHECK(strstr(view(t), "Can't save yet") != NULL && strstr(view(t), "> Hub address") != NULL);

    SECTION("unsaved changes: three-way prompt");
    reset(t, path); pf = plat(t);
    ss_mkdirs(dir);
    {   /* start from a saved, valid config */
        const char *base = "host = h\ndevice = d\n";
        char cfgdir[300]; snprintf(cfgdir, sizeof cfgdir, "%s/config/savesync", dir); ss_mkdirs(cfgdir);
        wr(path, base);
    }
    script(t, D, D, D, D, D, SUI_RIGHT, SUI_B, 0);          /* change 'when both sides changed', try to leave */
    sui_settings(&pf, path);
    CHECK(t->exhausted);                                    /* the prompt waited for a choice */
    CHECK(strstr(view(t), "unsaved changes") != NULL && strstr(view(t), "(A) Save and leave") != NULL
          && strstr(view(t), "(X) Leave without saving") != NULL && strstr(view(t), "(B) Keep editing") != NULL);
    script(t, D, D, D, D, D, SUI_RIGHT, SUI_B, SUI_B, 0);   /* (B) keeps editing: back in the list */
    t->pos = 0; t->exhausted = 0;
    sui_settings(&pf, path);
    CHECK(strstr(view(t), "* unsaved changes") != NULL && strstr(view(t), "Use the hub's") != NULL);
    script(t, D, D, D, D, D, SUI_RIGHT, SUI_B, SUI_X, 0);   /* (X) discards */
    saved = sui_settings(&pf, path);
    CHECK(saved == 0 && !t->exhausted);
    txt = slurp(path); CHECK(txt && !strstr(txt, "policy")); free(txt);
    script(t, D, D, D, D, D, SUI_RIGHT, SUI_B, SUI_A, 0);   /* (A) saves and leaves */
    saved = sui_settings(&pf, path);
    CHECK(saved == 1 && !t->exhausted);
    txt = slurp(path); CHECK(txt && strstr(txt, "policy = hub")); free(txt);

    SECTION("editing keeps the user's comments and other lines");
    {
        const char *old = "# my notes\nhost = h\n\n# important\ndevice = d\ninterval = 5\nuser = Alex|alex\n# end\n";
        reset(t, path); pf = plat(t);
        { char cfgdir[300]; snprintf(cfgdir, sizeof cfgdir, "%s/config/savesync", dir); ss_mkdirs(cfgdir); }
        wr(path, old);
        kb(t, 0, "newhost");
        script(t, SUI_A, SUI_PLUS, SUI_B, 0);
        sui_settings(&pf, path);
        txt = slurp(path);
        CHECK(txt && strstr(txt, "# my notes") && strstr(txt, "# important") && strstr(txt, "# end"));
        CHECK(strstr(txt, "host = newhost") && strstr(txt, "device = d") && strstr(txt, "interval = 5"));
        CHECK(strstr(txt, "user = Alex|alex"));
        free(txt);
    }

    SECTION("steppers, defaults and typed numbers");
    reset(t, path); pf = plat(t);
    { char cfgdir[300]; snprintf(cfgdir, sizeof cfgdir, "%s/config/savesync", dir); ss_mkdirs(cfgdir); }
    wr(path, "host = h\ndevice = d\n");
    script(t, D, D, D, D, D, D, SUI_RIGHT, SUI_RIGHT, SUI_LEFT,       /* backups 3 -> 4 -> 5 -> 4 */
           D, D, D, SUI_RIGHT, SUI_RIGHT,                              /* interval 5 -> 10 -> 15 */
           D, SUI_LEFT, SUI_LEFT, SUI_LEFT, SUI_LEFT, SUI_LEFT,        /* boot 60 -> 30 -> 15 -> 0 -> stays 0 */
           D, SUI_RIGHT, SUI_Y,                                        /* exit 5 -> 10 -> default 5 */
           SUI_PLUS, SUI_B, 0);
    sui_settings(&pf, path);
    CHECK(load_strict(path, &p) == 0 && p.keep_backups == 4 && p.interval_min == 15 && p.boot_delay_s == 0 && p.exit_delay_s == 5);
    reset(t, path); pf = plat(t);
    wr(path, "host = h\ndevice = d\n");
    kb(t, 0, "7"); kb(t, 0, "5000"); kb(t, 0, "12x"); kb(t, 0, "30");
    script(t, D, D, D, D, D, D, SUI_A,                                 /* backups: type 7 */
           D, D, D, SUI_A,                                             /* interval: 5000 -> rejected */
           SUI_A,                                                      /* interval: 12x -> rejected */
           SUI_A, SUI_PLUS, SUI_B, 0);                                 /* interval: 30 */
    sui_settings(&pf, path);
    CHECK(load_strict(path, &p) == 0 && p.keep_backups == 7 && p.interval_min == 30);
    CHECK(t->last_kind == SUI_KBD_NUMBER);

    SECTION("test connection uses the values on screen, saved or not");
    reset(t, path); pf = plat(t);
    wr(path, "host = old\ndevice = d\n");
    snprintf(t->test_msg, sizeof t->test_msg, "Connected. The hub has 3 title(s).");
    kb(t, 0, "10.0.0.7"); kb(t, 0, "tok");
    script(t, SUI_A, D, D, SUI_A, D, D, SUI_A, 0);       /* host=10.0.0.7 (unsaved), token=tok, then Test */
    sui_settings(&pf, path);
    CHECK(!strcmp(t->test_host, "10.0.0.7") && !strcmp(t->test_port, "8484") && !strcmp(t->test_token, "tok"));
    CHECK(strstr(view(t), "Connected. The hub has 3 title(s).") != NULL);
    reset(t, path); pf = plat(t);
    t->test_rc = -1; snprintf(t->test_msg, sizeof t->test_msg, "The hub answered but rejected the token.");
    wr(path, "host = h\ndevice = d\n");
    script(t, D, D, D, D, SUI_A, 0);
    sui_settings(&pf, path);
    CHECK(strstr(view(t), "rejected the token") != NULL);
    reset(t, path); pf = plat(t);
    script(t, D, D, D, D, SUI_A, 0);                       /* no host yet */
    sui_settings(&pf, path);
    CHECK(strstr(view(t), "Set the hub address and port first") != NULL && t->test_host[0] == 0);

    SECTION("profiles");
    reset(t, path); pf = plat(t);
    wr(path, "host = h\ndevice = d\n");
    t->nprofiles = 3; strcpy(t->profiles[0], "Alex"); strcpy(t->profiles[1], "Sam"); strcpy(t->profiles[2], "Kid");
    kb(t, 0, "Sam Main!");
    script(t, D, D, D, D, D, D, D, SUI_A,                  /* open Profiles */
           D, SUI_Y,                                       /* rename Sam */
           D, SUI_A,                                       /* Kid off */
           SUI_B, SUI_PLUS, SUI_B, 0);
    sui_settings(&pf, path);
    CHECK(load_strict(path, &p) == 0 && p.nusers == 2);
    CHECK(!strcmp(p.users[0].nick, "Alex") && !strcmp(p.users[0].alias, "alex") && !strcmp(p.users[1].nick, "Sam") && !strcmp(p.users[1].alias, "sam_main_"));
    reset(t, path); pf = plat(t);                           /* the last profile can't be turned off */
    t->nprofiles = 1; strcpy(t->profiles[0], "Solo");
    wr(path, "host = h\ndevice = d\n");
    script(t, D, D, D, D, D, D, D, SUI_A, SUI_A, 0);
    sui_settings(&pf, path);
    CHECK(strstr(view(t), "At least one profile has to sync") != NULL && strstr(view(t), "[x] Solo") != NULL);
    reset(t, path); pf = plat(t);
    wr(path, "host = h\ndevice = d\n");
    t->nprofiles = 0;
    script(t, D, D, D, D, D, D, D, SUI_A, 0);
    sui_settings(&pf, path);
    CHECK(strstr(view(t), "Couldn't read this console's profiles") != NULL);

    SECTION("games: toggling, paging, all on/off");
    reset(t, path); pf = plat(t);
    wr(path, "host = h\ndevice = d\n");
    {
        int i;
        t->ngames = 70;
        for (i = 0; i < 70; i++) { t->games[i].tid = 0x0100000000000000ULL + (uint64_t)i; snprintf(t->games[i].name, sizeof t->games[i].name, "Game %02d", i); }
    }
    script(t, D, D, D, D, D, D, D, D, SUI_A,               /* open Games */
           SUI_A,                                          /* toggle Game 00 off */
           SUI_R, SUI_R, SUI_R,                            /* page down to the end */
           SUI_B, SUI_PLUS, SUI_B, 0);
    sui_settings(&pf, path);
    CHECK(load_strict(path, &p) == 0 && p.nexcl == 1 && p.excl[0].tid == 0x0100000000000000ULL && !strcmp(p.excl[0].name, "Game 00"));
    reset(t, path); pf = plat(t);
    wr(path, "host = h\ndevice = d\n");
    t->ngames = 70;
    { int i; for (i = 0; i < 70; i++) { t->games[i].tid = 0x0100000000000000ULL + (uint64_t)i; snprintf(t->games[i].name, sizeof t->games[i].name, "Game %02d", i); } }
    script(t, D, D, D, D, D, D, D, D, SUI_A, SUI_R, SUI_R, SUI_R, 0);
    sui_settings(&pf, path);
    CHECK(strstr(view(t), "Game 69") != NULL && strstr(view(t), "(") != NULL && strstr(view(t), "of 70") != NULL);
    reset(t, path); pf = plat(t);                           /* 'all off' beyond the entry limit is reported */
    wr(path, "host = h\ndevice = d\n");
    t->ngames = 70;
    { int i; for (i = 0; i < 70; i++) { t->games[i].tid = 0x0100000000000000ULL + (uint64_t)i; snprintf(t->games[i].name, sizeof t->games[i].name, "Game %02d", i); } }
    script(t, D, D, D, D, D, D, D, D, SUI_A, SUI_Y, 0);
    sui_settings(&pf, path);
    CHECK(strstr(view(t), "couldn't be changed") != NULL);
    reset(t, path); pf = plat(t);                           /* allowlist mode is explained */
    wr(path, "host = h\ndevice = d\ntitle = 0100000000000001 One\n");
    t->ngames = 2;
    t->games[0].tid = 0x0100000000000001ULL; strcpy(t->games[0].name, "One"); t->games[1].tid = 0x0100000000000002ULL; strcpy(t->games[1].name, "Two");
    script(t, D, D, D, D, D, D, D, D, SUI_A, D, SUI_A, 0);
    sui_settings(&pf, path);
    CHECK(strstr(view(t), "'title =' list") != NULL && strstr(view(t), "[x] Two") != NULL && strstr(view(t), "2 of 2 synced") != NULL);
    reset(t, path); pf = plat(t);                           /* failure is explained */
    wr(path, "host = h\ndevice = d\n");
    t->games_rc = -1; t->games_err = 0x6A802;
    script(t, D, D, D, D, D, D, D, D, SUI_A, 0);
    sui_settings(&pf, path);
    CHECK(strstr(view(t), "(0x6A802)") != NULL && strstr(view(t), "exclude =") != NULL);

    SECTION("hostile names can't break the console (non-ASCII, escape codes)");
    reset(t, path); pf = plat(t);
    wr(path, "host = h\ndevice = d\n");
    t->ngames = 2;
    t->games[0].tid = 1; strcpy(t->games[0].name, "Pok\xc3\xa9mon \x1b[31mRED\x1b[0m \xe3\x83\x9d\xe3\x82\xb1");
    t->games[1].tid = 2; strcpy(t->games[1].name, "Normal");
    script(t, D, D, D, D, D, D, D, D, SUI_A, 0);
    sui_settings(&pf, path);
    CHECK(strstr(view(t), "Pok?mon") != NULL && !strchr(view(t), 0x1b));
    CHECK(g_bad_chars == 0);

    SECTION("a broken config.ini is reported, backed up on save, never silently lost");
    reset(t, path); pf = plat(t);
    wr(path, "host = h\nbogus line here\ndevice = d\n");
    kb(t, 0, "fresh-host"); kb(t, 0, "fresh-dev");
    script(t, SUI_A, D, D, D, SUI_A, SUI_PLUS, SUI_B, 0);
    sui_settings(&pf, path);
    {
        char bak[320]; char *b;
        snprintf(bak, sizeof bak, "%s.bak", path);
        b = slurp(bak); CHECK(b && strstr(b, "bogus line here")); free(b);
        CHECK(load_strict(path, &p) == 0 && !strcmp(p.host, "fresh-host"));
    }
    reset(t, path); pf = plat(t);
    wr(path, "host = h\nbogus line here\ndevice = d\n");
    script(t, SUI_B, 0);
    sui_settings(&pf, path);
    CHECK(strstr(view(t), "has a problem") != NULL);

    SECTION("closing the app from the system always gets out");
    reset(t, path); pf = plat(t);
    wr(path, "host = h\ndevice = d\n");
    script(t, D, D, D, D, D, SUI_RIGHT, SUI_QUIT, 0);
    sui_settings(&pf, path);
    CHECK(!t->exhausted);

    SECTION("home menu");
    reset(t, path); pf = plat(t);
    script(t, SUI_A, 0);                                    /* 'Sync now' with no config */
    sui_home(&pf, "SaveSync (Switch 1)", path);
    CHECK(t->syncs == 0 && strstr(view(t), "Set up the hub in Settings first") != NULL);
    CHECK(strstr(view(t), "Not set up yet") != NULL);
    reset(t, path); pf = plat(t);
    wr(path, "host = 10.0.0.2\nport = 9\ndevice = living\n");
    script(t, SUI_A, SUI_A, SUI_PLUS, 0);                   /* sync, back to menu, quit */
    sui_home(&pf, "SaveSync (Switch 1)", path);
    CHECK(t->syncs == 1 && !t->exhausted);
    reset(t, path); pf = plat(t);
    wr(path, "host = 10.0.0.2\nport = 9\ndevice = living\n");
    script(t, 0);
    t->ev[0] = SUI_B; t->nev = 1;                           /* idle on the home screen */
    sui_home(&pf, "SaveSync (Switch 1)", path);
    CHECK(strstr(view(t), "Hub: 10.0.0.2:9") != NULL && strstr(view(t), "This console: living") != NULL);
    CHECK(strstr(view(t), "(A) Select") != NULL && strstr(view(t), "(+) Quit") != NULL);
    reset(t, path); pf = plat(t);
    wr(path, "host = h\ndevice = d\n");
    script(t, D, SUI_A, SUI_B, D, SUI_A, 0);                /* Settings, back, then Quit */
    sui_home(&pf, "SaveSync (Switch 1)", path);
    CHECK(!t->exhausted);

    SECTION("conflict prompt: Nintendo buttons, and only A / Y / B decide");
    {
        ss_manifest l, h;
        char hash[SS_HASH_HEX];
        ss_manifest_init(&l); ss_manifest_init(&h);
        ss_sha256_hex("x", 1, hash);
        ss_manifest_add(&l, "slot0.dat", 2048, hash);
        ss_manifest_add(&h, "slot0.dat", 3 * 1024 * 1024, hash);
        ss_manifest_add(&h, "b", 10, hash);
        h.version = 12; h.updated = 1700000000; strcpy(h.device, "switch2-living");
        reset(t, path); pf = plat(t);
        script(t, SUI_LEFT, SUI_X, SUI_PLUS, SUI_A, 0);
        CHECK(sui_ask_conflict(&pf, "Zelda [Alex]", &l, &h) == SS_PULL);
        CHECK(strstr(view(t), "CONFLICT: Zelda [Alex]") && strstr(view(t), "(A) Use the hub's save")
              && strstr(view(t), "(Y) Keep this console's save") && strstr(view(t), "(B) Skip for now"));
        CHECK(strstr(view(t), "version 12, 2 file(s), 3.0 MB") && strstr(view(t), "changed by switch2-living, 2023-11-14"));
        script(t, SUI_Y, 0); t_clear(t); CHECK(sui_ask_conflict(&pf, "x", &l, &h) == SS_PUSH);
        script(t, SUI_B, 0); t_clear(t); CHECK(sui_ask_conflict(&pf, "x", &l, &h) == SS_NOTHING);
        script(t, SUI_QUIT, 0); t_clear(t); CHECK(sui_ask_conflict(&pf, "x", &l, &h) == SS_NOTHING);
        strcpy(h.device, "A very long device name that goes on and on and on and on");   /* must still fit */
        script(t, SUI_B, 0); t_clear(t); sui_ask_conflict(&pf, "A game with a really long name that keeps going and going and going", &l, &h);
        ss_manifest_free(&l); ss_manifest_free(&h);
    }

    SECTION("every frame, in every scenario above, fit the console");
    if (g_first_bad[0]) printf("  first bad frame (%s):\n%s\n", g_first_bad_why, g_first_bad);
    CHECK(g_bad_width == 0 && g_bad_rows == 0 && g_bad_chars == 0 && g_esc_leak == 0);

    free(t);
    printf("\n%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
