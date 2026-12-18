/* SaveSync interactive app (libnx text console): home menu, settings, sync.
 * All logic lives in ../ui/settings_ui.c and the files in ../shared; this file only connects it to the
 * console: text output, buttons, the Nintendo on-screen keyboard (swkbd), network status.
 *
 * Run it from hbmenu with the game CLOSED (not suspended in the background):
 * a game that is running holds its save open and it cannot be mounted. */
#include <stdio.h>
#include <string.h>

#include <switch.h>

#include "app.h"
#include "settings_ui.h"

#ifndef SS_CONSOLE_NAME
#define SS_CONSOLE_NAME "Switch"
#endif

static PadState g_pad;
static sui_platform g_pf;

/* ---- output ---------------------------------------------------------------- */
static void c_clear(void *u) { (void)u; consoleClear(); }
static void c_puts(void *u, const char *s) { (void)u; fputs(s, stdout); }
static void c_flush(void *u) { (void)u; consoleUpdate(NULL); }

/* ---- buttons ----------------------------------------------------------------- */
#define B_UP (HidNpadButton_Up | HidNpadButton_StickLUp)
#define B_DOWN (HidNpadButton_Down | HidNpadButton_StickLDown)
#define B_LEFT (HidNpadButton_Left | HidNpadButton_StickLLeft)
#define B_RIGHT (HidNpadButton_Right | HidNpadButton_StickLRight)

/* Blocks until a button is pressed. The D-Pad / left stick repeat while held, which makes
 * long lists (games) bearable. consoleUpdate() also paces the loop to the display. */
static sui_event c_wait(void *u) {
    static int held_frames;
    (void)u;
    while (appletMainLoop()) {
        u64 down, held;
        padUpdate(&g_pad);
        down = padGetButtonsDown(&g_pad);
        held = padGetButtons(&g_pad);

        if (down & HidNpadButton_A) return SUI_A;
        if (down & HidNpadButton_B) return SUI_B;
        if (down & HidNpadButton_X) return SUI_X;
        if (down & HidNpadButton_Y) return SUI_Y;
        if (down & HidNpadButton_L) return SUI_L;
        if (down & HidNpadButton_R) return SUI_R;
        if (down & HidNpadButton_ZL) return SUI_ZL;
        if (down & HidNpadButton_ZR) return SUI_ZR;
        if (down & HidNpadButton_Plus) return SUI_PLUS;
        if (down & HidNpadButton_Minus) return SUI_MINUS;

        if (held & (B_UP | B_DOWN | B_LEFT | B_RIGHT)) {
            int fire = (down & (B_UP | B_DOWN | B_LEFT | B_RIGHT)) != 0;
            held_frames = fire ? 0 : held_frames + 1;
            if (!fire && held_frames >= 24 && held_frames % 5 == 0) fire = 1;
            if (fire) {
                if (held & B_UP) return SUI_UP;
                if (held & B_DOWN) return SUI_DOWN;
                if (held & B_LEFT) return SUI_LEFT;
                return SUI_RIGHT;
            }
        } else {
            held_frames = 0;
        }
        consoleUpdate(NULL);
    }
    return SUI_QUIT; /* the system is closing us (HOME menu "close", sleep, ...) */
}

/* ---- the Nintendo software keyboard --------------------------------------------- */
static int c_text(void *u, const char *header, const char *initial, sui_kbd_kind kind, int maxlen,
                  char *out, size_t outsz) {
    SwkbdConfig kbd;
    u64 t0 = armGetSystemTick();
    Result rc;
    (void)u;

    rc = swkbdCreate(&kbd, 0);
    if (R_FAILED(rc)) return -1;
    swkbdConfigMakePresetDefault(&kbd);
    if (kind == SUI_KBD_NUMBER) swkbdConfigSetType(&kbd, SwkbdType_NumPad);
    swkbdConfigSetHeaderText(&kbd, header);
    swkbdConfigSetInitialText(&kbd, initial);
    swkbdConfigSetStringLenMax(&kbd, (u32)maxlen);
    out[0] = 0;
    rc = swkbdShow(&kbd, out, outsz);
    swkbdClose(&kbd);
    if (R_SUCCEEDED(rc)) return 0;
    /* Cancelling also comes back as a failure. If it failed almost instantly, the applet never
     * appeared (not available here): report that, so the menu can say how to edit by hand. */
    return armTicksToNs(armGetSystemTick() - t0) < 400000000ULL ? -1 : 1;
}

/* ---- system information ----------------------------------------------------------- */
static int wifi_connected(void) {
    NifmInternetConnectionType type;
    u32 strength;
    NifmInternetConnectionStatus status;
    if (R_FAILED(nifmGetInternetConnectionStatus(&type, &strength, &status))) return 0;
    return status == NifmInternetConnectionStatus_Connected;
}

static int c_profiles(void *u, char (*nicks)[40], int max) { (void)u; return app_list_profiles(nicks, max); }
static int c_games(void *u, app_game *out, int max, unsigned *err) { (void)u; return app_list_games(out, max, err); }
static int c_test(void *u, const char *h, const char *p, const char *t, char *msg, size_t n) {
    (void)u;
    if (!wifi_connected()) {
        snprintf(msg, n, "This console isn't connected to a network.");
        return -1;
    }
    return app_test_connection(h, p, t, msg, n);
}

/* ---- syncing ------------------------------------------------------------------------ */
static void s_log(void *u, const char *line) { (void)u; printf("%s\n", line); consoleUpdate(NULL); }
static ss_action s_ask(void *u, const char *label, ss_manifest *l, ss_manifest *h) {
    (void)u;
    return sui_ask_conflict(&g_pf, label, l, h);
}

static void c_sync(void *u) {
    app_ui ui;
    app_summary sum;
    (void)u;
    if (!wifi_connected()) {
        printf("No network connection. Connect to Wi-Fi and try again.\n");
        consoleUpdate(NULL);
        return;
    }
    memset(&ui, 0, sizeof ui);
    ui.log = s_log;
    ui.ask_conflict = s_ask;
    printf("Syncing...\n\n");
    consoleUpdate(NULL);
    if (app_run(APP_CONFIG, &ui, &sum) == 0)
        printf("\nDone: %d synced, %d already in sync, %d skipped, %d failed.\n", sum.synced,
               sum.unchanged, sum.skipped, sum.failed);
    consoleUpdate(NULL);
}

int main(void) {
    consoleInit(NULL);
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&g_pad);

    /* Report what failed instead of silently carrying on: this matters most on a new platform. */
    {
        Result r;
        r = socketInitializeDefault();
        if (R_FAILED(r)) printf("Warning: network setup failed (0x%X)\n", (unsigned)r);
        r = nifmInitialize(NifmServiceType_User);
        if (R_FAILED(r)) printf("Warning: network status unavailable (0x%X)\n", (unsigned)r);
        r = accountInitialize(AccountServiceType_Application);
        if (R_FAILED(r)) printf("Warning: profile service unavailable (0x%X)\n", (unsigned)r);
        r = nsInitialize(); /* only used for game names; everything works without it */
        if (R_FAILED(r)) printf("Note: game names unavailable (0x%X); showing title IDs\n", (unsigned)r);
        consoleUpdate(NULL);
    }
    app_lock_acquire(); /* tells the background module to stand down while we work */

    memset(&g_pf, 0, sizeof g_pf);
    g_pf.clear = c_clear;
    g_pf.puts = c_puts;
    g_pf.flush = c_flush;
    g_pf.wait_event = c_wait;
    g_pf.text_input = c_text;
    g_pf.list_profiles = c_profiles;
    g_pf.list_games = c_games;
    g_pf.test_connection = c_test;
    g_pf.run_sync = c_sync;

    sui_home(&g_pf, "SaveSync (" SS_CONSOLE_NAME ")", APP_CONFIG);

    app_lock_release();
    nsExit();
    accountExit();
    nifmExit();
    socketExit();
    consoleExit(NULL);
    return 0;
}
