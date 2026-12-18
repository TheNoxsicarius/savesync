/* Prints what each menu screen looks like on the console (ANSI colours stripped), so the layout
 * can be reviewed without a Switch.   Build+run: see ../../tools/preview_ui.sh */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "prefs.h"
#include "settings_ui.h"

typedef struct { sui_event ev[256]; int n, pos; char cur[16384]; int shots; int want; const char *title; } P;
static void strip(char *d, const char *s) { while (*s) { if (*s == 0x1b && s[1] == '[') { s += 2; while (*s && *s != 'm') s++; if (*s) s++; } else *d++ = *s++; } *d = 0; }
static void p_clear(void *u) { ((P *)u)->cur[0] = 0; }
static void p_puts(void *u, const char *s) { P *p = u; strncat(p->cur, s, sizeof p->cur - strlen(p->cur) - 1); }
static void p_flush(void *u) { (void)u; }
static sui_event p_wait(void *u) {
    P *p = u;
    if (p->pos >= p->n) {                        /* script over: show the frame the user would be looking at */
        char s[16384]; strip(s, p->cur);
        printf("\n===== %s =====\n%s=====\n", p->title, s);
        return SUI_QUIT;
    }
    return p->ev[p->pos++];
}
static int p_text(void *u, const char *h, const char *i, sui_kbd_kind k, int m, char *o, size_t n) { (void)u;(void)h;(void)i;(void)k;(void)m;(void)o;(void)n; return 1; }
static int p_prof(void *u, char (*n)[40], int max) { (void)u; (void)max; strcpy(n[0], "Alex"); strcpy(n[1], "Sam"); strcpy(n[2], "Kid"); return 3; }
static int p_games(void *u, app_game *o, int max, unsigned *e) {
    static const char *names[] = {"Animal Crossing: New Horizons", "Super Mario Odyssey", "The Legend of Zelda: Breath of the Wild",
        "Pok\xc3\xa9mon Sword", "Splatoon 3", "Celeste", "Hades", "Stardew Valley"};
    int i; (void)u; (void)e; (void)max;
    for (i = 0; i < 8; i++) { o[i].tid = 0x0100000000000000ULL + (uint64_t)i; snprintf(o[i].name, sizeof o[i].name, "%s", names[i]); }
    return 8;
}
static int p_test(void *u, const char *h, const char *p, const char *t, char *m, size_t n) { (void)u;(void)h;(void)p;(void)t; snprintf(m, n, "Connected. The hub has 12 title(s)."); return 0; }
static void p_sync(void *u) { (void)u; }

static void run(P *p, const char *title, int which, const char *cfg, sui_event first, ...) {
    sui_platform pf; va_list ap; int e; char path[] = "/tmp/preview-cfg-XXXXXX";
    int fd = mkstemp(path);
    if (fd >= 0) { if (cfg) { ssize_t w = write(fd, cfg, strlen(cfg)); (void)w; } close(fd); }
    if (!cfg) unlink(path);
    memset(p, 0, sizeof *p); p->title = title;
    memset(&pf, 0, sizeof pf);
    pf.user = p; pf.clear = p_clear; pf.puts = p_puts; pf.flush = p_flush; pf.wait_event = p_wait;
    pf.text_input = p_text; pf.list_profiles = p_prof; pf.list_games = p_games; pf.test_connection = p_test; pf.run_sync = p_sync;
    va_start(ap, first); e = first;
    while (e != SUI_NONE) { p->ev[p->n++] = (sui_event)e; e = va_arg(ap, int); }
    va_end(ap);
    if (which == 0) sui_home(&pf, "SaveSync (Switch 1)", path); else sui_settings(&pf, path);
    unlink(path);
}
int main(void) {
    P *p = calloc(1, sizeof *p);
    const char *ok = "host = 192.168.1.10\nport = 8484\ntoken = hunter2secret\ndevice = switch1-bedroom\npolicy = ask\n";
    run(p, "HOME (configured)", 0, ok, SUI_NONE);
    run(p, "HOME (first run, nothing set up)", 0, NULL, SUI_NONE);
    run(p, "SETTINGS (top)", 1, ok, SUI_NONE);
    run(p, "SETTINGS (policy row selected, one change made)", 1, ok, SUI_DOWN, SUI_DOWN, SUI_DOWN, SUI_DOWN, SUI_DOWN, SUI_RIGHT, SUI_NONE);
    run(p, "SETTINGS (background section)", 1, ok, SUI_DOWN, SUI_DOWN, SUI_DOWN, SUI_DOWN, SUI_DOWN, SUI_DOWN, SUI_DOWN, SUI_DOWN, SUI_DOWN, SUI_NONE);
    run(p, "PROFILES", 1, ok, SUI_DOWN, SUI_DOWN, SUI_DOWN, SUI_DOWN, SUI_DOWN, SUI_DOWN, SUI_DOWN, SUI_A, SUI_DOWN, SUI_DOWN, SUI_A, SUI_NONE);
    run(p, "GAMES", 1, ok, SUI_DOWN, SUI_DOWN, SUI_DOWN, SUI_DOWN, SUI_DOWN, SUI_DOWN, SUI_DOWN, SUI_DOWN, SUI_A, SUI_DOWN, SUI_A, SUI_DOWN, SUI_DOWN, SUI_A, SUI_NONE);
    run(p, "UNSAVED CHANGES prompt", 1, ok, SUI_DOWN, SUI_DOWN, SUI_DOWN, SUI_DOWN, SUI_DOWN, SUI_RIGHT, SUI_B, SUI_NONE);
    run(p, "TEST CONNECTION result", 1, ok, SUI_DOWN, SUI_DOWN, SUI_DOWN, SUI_DOWN, SUI_A, SUI_NONE);
    free(p);
    return 0;
}
