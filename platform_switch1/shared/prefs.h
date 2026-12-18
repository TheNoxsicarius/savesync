/* SaveSync settings: parse config.ini, validate, and write it back WITHOUT losing
 * the user's comments. Pure C, no console calls (tested on a PC). The GUI, the
 * interactive apps and the background module all go through this. */
#ifndef PREFS_H
#define PREFS_H

#include <stddef.h>
#include <stdint.h>

#define PREFS_MAX_TITLES 64
#define PREFS_MAX_EXCL 64
#define PREFS_MAX_USERS 8

typedef enum { PREFS_POL_ASK, PREFS_POL_HUB, PREFS_POL_LOCAL } prefs_policy;

typedef struct { char nick[40]; char alias[48]; } prefs_user;
typedef struct { uint64_t tid; char name[48]; } prefs_title;

typedef struct {
    char host[128], port[8], token[128], device[65];
    int policy;          /* prefs_policy */
    int keep_backups;    /* 1..50 (config 0 is read as the default 3) */
    int interval_min;    /* background hub check, minutes; 0 = off */
    int boot_delay_s, exit_delay_s;
    prefs_title titles[PREFS_MAX_TITLES]; int ntitles; /* if any: ONLY these sync */
    prefs_title excl[PREFS_MAX_EXCL];     int nexcl;   /* never sync these */
    prefs_user users[PREFS_MAX_USERS];    int nusers;  /* if any: ONLY these profiles sync */
} prefs_t;

/* defaults shown in the GUI and used when a key is absent */
#define PREFS_DEF_PORT "8484"
#define PREFS_DEF_KEEP 3
#define PREFS_DEF_INTERVAL 5
#define PREFS_DEF_BOOT 60
#define PREFS_DEF_EXIT 5

void prefs_defaults(prefs_t *p);

/* Parse config text (it is modified). With `strict` the hub address, device name
 * and a valid shape are required (what the sync code needs); without it a missing or
 * half-filled file is fine (what the settings screen needs). 0 ok, -1 error text in err. */
int prefs_parse(char *text, prefs_t *p, int strict, char *err, size_t en);

/* Check a value as the user edits it. 0 ok, -1 with a short reason. */
int prefs_check_host(const char *v, char *err, size_t en);
int prefs_check_port(const char *v, char *err, size_t en);
int prefs_check_device(const char *v, char *err, size_t en);
int prefs_check_token(const char *v, char *err, size_t en);
/* Everything the sync code requires (host, port, device, ranges). */
int prefs_validate(const prefs_t *p, char *err, size_t en);

/* New config text from `old_text` (may be NULL): known keys are updated in place, comments and
 * blank lines are kept, list keys (user/exclude/title) are rewritten at the end. malloc'd. */
char *prefs_render(const char *old_text, const prefs_t *p);
int prefs_equal(const prefs_t *a, const prefs_t *b);

/* ---- helpers the GUI uses ---- */
/* lowercase, [a-z0-9._-] only: the shared profile name for a nickname */
void prefs_alias_from(const char *src, char *dst, size_t n);

/* Is this game synced under the current settings? (allowlist: listed; otherwise: not excluded) */
int prefs_game_enabled(const prefs_t *p, uint64_t tid);
void prefs_set_game(prefs_t *p, uint64_t tid, const char *name, int enabled);

typedef struct { char nick[40]; int enabled; char alias[48]; } prefs_profile;
/* rows for the profiles currently on the console */
void prefs_profiles_get(const prefs_t *p, const char (*nicks)[40], int n, prefs_profile *rows);
/* write the rows back; keeps mappings for profiles not on this console. -1 if none enabled. */
int prefs_profiles_apply(prefs_t *p, const prefs_profile *rows, int n);

#endif
