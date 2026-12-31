/* SaveSync for Switch 1: application logic (no UI, no service init).
 * main.c owns console/pad/network init; this file does the actual work and
 * talks to the user only through app_ui, so it can be tested on a PC. */
#ifndef APP_H
#define APP_H

#include "savesync.h"

#define APP_ROOT   "sdmc:/switch/savesync"
#define APP_CONFIG "sdmc:/config/savesync/config.ini"
#define APP_LOCK   APP_ROOT "/app.lock"

typedef struct {
    void *user;
    /* one line of progress text */
    void (*log)(void *user, const char *line);
    /* real conflict: return SS_PULL (take hub's), SS_PUSH (keep this
     * console's), or SS_NOTHING (skip). May be NULL: conflicts are skipped. */
    ss_action (*ask_conflict)(void *user, const char *label, ss_manifest *local,
                              ss_manifest *hub);
    /* asked before each save: nonzero ends the pass (a game was launched). May be NULL. */
    int (*should_stop)(void *user);
} app_ui;

typedef struct {
    int unchanged; /* already in sync */
    int synced;    /* pushed, pulled, or resolved a conflict */
    int skipped;   /* no save for that user, or a conflict left unresolved */
    int failed;
    int retry;     /* how many of the above are worth trying again soon
                    * (save busy, hub unreachable, I/O error) */
} app_summary;

typedef struct {
    int interval_min; /* background: hub check period, 0 = off (default 5) */
    int boot_delay_s; /* background: wait after boot before the first pass (60) */
    int exit_delay_s; /* background: wait after a game closes before syncing it (5) */
} app_settings;

/* ---- building blocks (used by the background module) ---- */
/* Parse the config and read profiles. Call before each pass. 0 = ready, <0 = log says why. */
int app_init(const char *config_path, const app_ui *ui);
const app_settings *app_get_settings(void);
int app_sync_all(const app_ui *ui, app_summary *sum);                       /* every save */
int app_sync_title(uint64_t tid, const app_ui *ui, app_summary *sum);       /* a game just closed */
int app_sync_hub_changes(const app_ui *ui, app_summary *sum);               /* pull what others uploaded */
void app_lock_acquire(void);   /* interactive app: tell the background module to stand down */
void app_lock_release(void);
int app_lock_held(void);

/* ---- for the settings screens (independent of the saved config) ---- */
typedef struct { uint64_t tid; char name[64]; } app_game;
/* console profile nicknames; returns the count, or -1 */
int app_list_profiles(char (*nicks)[40], int max);
/* every game with an account save on this console, sorted by name; -1 (and *err = result code) on failure */
int app_list_games(app_game *out, int max, unsigned *err);
/* ask the hub for its title list with these exact settings; msg explains any failure. 0 = ok */
int app_test_connection(const char *host, const char *port, const char *token, char *msg, size_t n);

/* ---- the interactive app ---- */
/* Returns 0 if the run happened (individual titles may still have failed),
 * <0 if the config could not be read/validated. */
int app_run(const char *config_path, const app_ui *ui, app_summary *sum);

#endif
