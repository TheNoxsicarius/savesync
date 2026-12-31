#include "sched.h"

#include <string.h>

static int find_pending(const sched_t *s, uint64_t tid) {
    int i;
    for (i = 0; i < s->npending; i++)
        if (s->pending[i].tid == tid) return i;
    return -1;
}

static void remove_pending(sched_t *s, int i) {
    memmove(&s->pending[i], &s->pending[i + 1], (size_t)(s->npending - i - 1) * sizeof s->pending[0]);
    s->npending--;
}

static void add_pending(sched_t *s, uint64_t tid, uint32_t due) {
    int i = find_pending(s, tid);
    if (i >= 0) { /* same game closed again: restart its countdown */
        s->pending[i].due = due;
        s->pending[i].tries = 0;
        return;
    }
    if (s->npending == SCHED_MAX_PENDING) remove_pending(s, 0); /* drop the oldest */
    s->pending[s->npending].tid = tid;
    s->pending[s->npending].due = due;
    s->pending[s->npending].tries = 0;
    s->npending++;
}

void sched_init(sched_t *s, uint32_t boot_delay_s, uint32_t exit_delay_s, uint32_t interval_s) {
    memset(s, 0, sizeof *s);
    s->boot_delay_s = boot_delay_s;
    s->exit_delay_s = exit_delay_s;
    s->interval_s = interval_s;
    s->retry_s = 30;
    s->all_due = boot_delay_s;
}

void sched_configure(sched_t *s, uint32_t exit_delay_s, uint32_t interval_s, uint32_t now_s) {
    s->exit_delay_s = exit_delay_s;
    if (interval_s != s->interval_s) {
        s->interval_s = interval_s;
        if (s->full_pass_done && interval_s) s->next_periodic = now_s + interval_s;
    }
}

void sched_request_full(sched_t *s, uint32_t now_s) {
    s->full_pass_done = 0;
    s->all_due = now_s;
}

sched_action sched_step(sched_t *s, uint32_t now_s, uint64_t running_tid, int online, int blocked) {
    sched_action none = {SCHED_NONE, 0};
    int i;

    if (running_tid) {            /* a game is up: remember it, touch nothing */
        s->was_running = 1;
        s->cur_tid = running_tid;
        return none;
    }
    if (s->was_running) {         /* it just closed */
        s->was_running = 0;
        add_pending(s, s->cur_tid, now_s + s->exit_delay_s);
        s->cur_tid = 0;
    }
    if (blocked || !online) return none;
    if (now_s < s->boot_delay_s) return none; /* let the system and network settle first */

    if (!s->full_pass_done && now_s >= s->all_due) {
        sched_action a = {SCHED_SYNC_ALL, 0};
        return a;
    }
    for (i = 0; i < s->npending; i++) {
        if (s->pending[i].due <= now_s) {
            sched_action a = {SCHED_SYNC_TITLE, s->pending[i].tid};
            return a;
        }
    }
    /* A game that just closed gets its own sync first; the probe waits out its countdown.
     * (Titles already in retry backoff don't hold the probe back.) */
    for (i = 0; i < s->npending; i++)
        if (s->pending[i].tries == 0) return none;
    if (s->full_pass_done && s->interval_s && now_s >= s->next_periodic) {
        sched_action a = {SCHED_SYNC_CHANGES, 0};
        return a;
    }
    return none;
}

void sched_done(sched_t *s, sched_action a, uint32_t now_s, int retry) {
    int i;
    switch (a.kind) {
    case SCHED_SYNC_ALL:
        if (retry) {
            s->all_due = now_s + s->retry_s;
        } else {
            s->full_pass_done = 1;
            s->next_periodic = now_s + s->interval_s;
            s->npending = 0; /* the full pass covered every title that had closed so far */
        }
        break;
    case SCHED_SYNC_TITLE:
        i = find_pending(s, a.tid);
        if (i < 0) break;
        if (!retry) { remove_pending(s, i); break; }
        s->pending[i].tries++;
        if (s->pending[i].tries >= SCHED_MAX_TRIES) { remove_pending(s, i); break; }
        {
            uint32_t back = s->retry_s * s->pending[i].tries;
            if (back > SCHED_BACKOFF_CAP_S) back = SCHED_BACKOFF_CAP_S;
            s->pending[i].due = now_s + back;
        }
        break;
    case SCHED_SYNC_CHANGES:
        s->next_periodic = now_s + (retry ? s->retry_s : s->interval_s);
        break;
    default:
        break;
    }
}
