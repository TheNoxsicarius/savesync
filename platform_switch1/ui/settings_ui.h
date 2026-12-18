/* Text-console menus for SaveSync: home, settings, profiles, games, conflict prompt.
 * Pure C against a tiny platform interface, so every screen is tested on a PC by
 * scripting button presses. ASCII only (the console font has no other glyphs), at
 * most 80 columns x 44 rows. Buttons are named the Nintendo way: (A) (B) (X) (Y)
 * (L) (R) (ZL) (ZR) (+) (-); (A) confirms and (B) goes back. */
#ifndef SETTINGS_UI_H
#define SETTINGS_UI_H

#include <stddef.h>

#include "app.h"
#include "savesync.h"

typedef enum {
    SUI_NONE, SUI_UP, SUI_DOWN, SUI_LEFT, SUI_RIGHT,
    SUI_A, SUI_B, SUI_X, SUI_Y, SUI_L, SUI_R, SUI_ZL, SUI_ZR, SUI_PLUS, SUI_MINUS,
    SUI_QUIT /* the system asked the app to close */
} sui_event;

typedef enum { SUI_KBD_TEXT, SUI_KBD_NUMBER } sui_kbd_kind;

typedef struct {
    void *user;
    void (*clear)(void *u);
    void (*puts)(void *u, const char *s);          /* append; may contain \n and ANSI colour codes */
    void (*flush)(void *u);                        /* make what was printed visible */
    sui_event (*wait_event)(void *u);              /* block for the next button press */
    /* 0 = text in out, 1 = cancelled, <0 = the keyboard is unavailable */
    int (*text_input)(void *u, const char *header, const char *initial, sui_kbd_kind kind,
                      int maxlen, char *out, size_t outsz);
    int (*list_profiles)(void *u, char (*nicks)[40], int max);
    int (*list_games)(void *u, app_game *out, int max, unsigned *err);
    int (*test_connection)(void *u, const char *host, const char *port, const char *token,
                           char *msg, size_t n);
    void (*run_sync)(void *u);                     /* does a sync, printing progress via puts/flush */
} sui_platform;

/* Home menu: Sync now / Settings / Quit. Returns when the user quits. */
void sui_home(const sui_platform *pf, const char *title, const char *config_path);

/* Settings menu. Returns 1 if anything was saved. */
int sui_settings(const sui_platform *pf, const char *config_path);

/* Conflict prompt for the sync passes: returns SS_PULL, SS_PUSH or SS_NOTHING (skip). */
ss_action sui_ask_conflict(const sui_platform *pf, const char *label, ss_manifest *local, ss_manifest *hub);

/* Prints "Press (A) to continue" style prompt and waits for (A) or (B). */
void sui_wait_continue(const sui_platform *pf);

#endif
