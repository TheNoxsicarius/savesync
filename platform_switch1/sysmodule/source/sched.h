/* When should the background module do what? Pure logic, no console calls,
 * so it is unit-tested on a PC. The caller supplies the facts (time, which
 * game is running, network, app lock) and performs the returned action.
 *
 * Rules:
 *  - Nothing runs while a game is running (it holds its save open), while the
 *    interactive app is open, while offline, or before boot_delay. Work waits.
 *  - After boot_delay: one full pass over every save.
 *  - A game closing queues a sync of just that title after exit_delay; that
 *    sync goes before any hub probe.
 *  - Every interval: a cheap "did the hub change?" probe.
 *  - Failures back off and retry; a title that keeps failing is given up on
 *    (the next full pass at boot, or the next time that game closes, covers it).
 */
#ifndef SCHED_H
#define SCHED_H

#include <stdint.h>

#define SCHED_MAX_PENDING 8
#define SCHED_MAX_TRIES 12
#define SCHED_BACKOFF_CAP_S 300

typedef enum { SCHED_NONE, SCHED_SYNC_ALL, SCHED_SYNC_TITLE, SCHED_SYNC_CHANGES } sched_kind;

typedef struct {
    sched_kind kind;
    uint64_t tid; /* for SCHED_SYNC_TITLE */
} sched_action;

typedef struct {
    uint32_t boot_delay_s, exit_delay_s, interval_s /* 0 = no periodic probe */;
    uint32_t retry_s; /* base backoff, grows linearly with tries */

    int full_pass_done;
    uint32_t all_due;       /* earliest time for the next full-pass attempt */
    uint32_t next_periodic;

    int was_running;
    uint64_t cur_tid;

    struct { uint64_t tid; uint32_t due; uint32_t tries; } pending[SCHED_MAX_PENDING];
    int npending;
} sched_t;

void sched_init(sched_t *s, uint32_t boot_delay_s, uint32_t exit_delay_s, uint32_t interval_s);
/* Apply (possibly changed) settings from the config without losing state. */
void sched_configure(sched_t *s, uint32_t exit_delay_s, uint32_t interval_s, uint32_t now_s);

/* running_tid: program id of the running game, 0 if none.
 * online: network is up. blocked: the interactive app is open. */
sched_action sched_step(sched_t *s, uint32_t now_s, uint64_t running_tid, int online, int blocked);

/* "Sync now": queue another full pass. It still waits for games to close and the network. */
void sched_request_full(sched_t *s, uint32_t now_s);

/* Report the outcome of an action returned by sched_step. retry != 0 means
 * "didn't fully work, try again later". */
void sched_done(sched_t *s, sched_action a, uint32_t now_s, int retry);

#endif
