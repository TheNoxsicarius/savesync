#include <stdio.h>
#include <string.h>

#include "../source/sched.h"

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("  FAIL line %d: %s\n", __LINE__, #c); } } while (0)
#define SECTION(n) printf("- %s\n", n)

#define GAME_A 0x0100AAAA00000000ULL
#define GAME_B 0x0100BBBB00000000ULL

static sched_action step(sched_t *s, uint32_t t, uint64_t run, int on, int blk) {
    return sched_step(s, t, run, on, blk);
}

int main(void) {
    sched_t s;
    sched_action a;
    uint32_t t;

    SECTION("boot: wait, then one full pass, then periodic probes");
    sched_init(&s, 60, 5, 300);
    CHECK(step(&s, 0, 0, 1, 0).kind == SCHED_NONE);
    CHECK(step(&s, 59, 0, 1, 0).kind == SCHED_NONE);
    a = step(&s, 60, 0, 1, 0);
    CHECK(a.kind == SCHED_SYNC_ALL);
    sched_done(&s, a, 70, 0);                       /* the pass itself took 10s */
    CHECK(step(&s, 71, 0, 1, 0).kind == SCHED_NONE);
    CHECK(step(&s, 369, 0, 1, 0).kind == SCHED_NONE);
    a = step(&s, 370, 0, 1, 0);
    CHECK(a.kind == SCHED_SYNC_CHANGES);
    sched_done(&s, a, 371, 0);
    CHECK(step(&s, 670, 0, 1, 0).kind == SCHED_NONE);
    CHECK(step(&s, 671, 0, 1, 0).kind == SCHED_SYNC_CHANGES);

    SECTION("offline: nothing runs, work waits, resumes when online");
    sched_init(&s, 10, 5, 300);
    CHECK(step(&s, 500, 0, 0, 0).kind == SCHED_NONE);
    CHECK(step(&s, 501, 0, 1, 0).kind == SCHED_SYNC_ALL);

    SECTION("a failed full pass retries after the backoff, not immediately");
    sched_init(&s, 10, 5, 300);
    a = step(&s, 10, 0, 1, 0);
    sched_done(&s, a, 12, 1);
    CHECK(step(&s, 13, 0, 1, 0).kind == SCHED_NONE);
    CHECK(step(&s, 42, 0, 1, 0).kind == SCHED_SYNC_ALL);

    SECTION("a running game blocks everything; closing it queues exactly that title");
    sched_init(&s, 0, 5, 300);
    a = step(&s, 0, 0, 1, 0);
    sched_done(&s, a, 1, 0);                        /* boot pass done */
    CHECK(step(&s, 100, GAME_A, 1, 0).kind == SCHED_NONE);
    CHECK(step(&s, 400, GAME_A, 1, 0).kind == SCHED_NONE);   /* periodic is due but a game runs */
    CHECK(step(&s, 600, GAME_A, 1, 0).kind == SCHED_NONE);
    a = step(&s, 601, 0, 1, 0);                     /* game closed at t=601 */
    CHECK(a.kind == SCHED_NONE);                    /* exit_delay not over: the overdue probe waits behind the title */
    a = step(&s, 606, 0, 1, 0);
    CHECK(a.kind == SCHED_SYNC_TITLE && a.tid == GAME_A);
    sched_done(&s, a, 607, 0);
    a = step(&s, 608, 0, 1, 0);
    CHECK(a.kind == SCHED_SYNC_CHANGES);            /* overdue probe runs after the title */

    SECTION("a busy save (game still releasing it) backs off and retries");
    sched_init(&s, 0, 5, 0);
    sched_done(&s, step(&s, 0, 0, 1, 0), 0, 0);
    step(&s, 100, GAME_A, 1, 0);
    CHECK(step(&s, 101, 0, 1, 0).kind == SCHED_NONE);
    a = step(&s, 106, 0, 1, 0);
    CHECK(a.kind == SCHED_SYNC_TITLE);
    sched_done(&s, a, 106, 1);                      /* try 1 failed -> +30s */
    CHECK(step(&s, 135, 0, 1, 0).kind == SCHED_NONE);
    a = step(&s, 136, 0, 1, 0);
    CHECK(a.kind == SCHED_SYNC_TITLE);
    sched_done(&s, a, 136, 1);                      /* try 2 failed -> +60s */
    CHECK(step(&s, 195, 0, 1, 0).kind == SCHED_NONE);
    a = step(&s, 196, 0, 1, 0);
    CHECK(a.kind == SCHED_SYNC_TITLE);
    sched_done(&s, a, 196, 0);                      /* succeeded */
    CHECK(step(&s, 10000, 0, 1, 0).kind == SCHED_NONE);   /* and interval 0 means no probes */

    SECTION("backoff is capped and a hopeless title is eventually given up on");
    sched_init(&s, 0, 1, 0);
    sched_done(&s, step(&s, 0, 0, 1, 0), 0, 0);
    step(&s, 10, GAME_A, 1, 0);
    t = 11;
    {
        int tries = 0;
        uint32_t last_gap = 0;
        for (;;) {
            a = step(&s, t, 0, 1, 0);
            if (a.kind == SCHED_NONE) { t++; if (t > 100000) break; continue; }
            CHECK(a.kind == SCHED_SYNC_TITLE);
            tries++;
            sched_done(&s, a, t, 1);
            if (s.npending == 0) break;
            last_gap = s.pending[0].due - t;
        }
        CHECK(tries == SCHED_MAX_TRIES);
        CHECK(last_gap <= SCHED_BACKOFF_CAP_S);
        CHECK(step(&s, t + 100000, 0, 1, 0).kind == SCHED_NONE);
    }

    SECTION("the interactive app (lock) pauses everything; nothing is lost");
    sched_init(&s, 0, 5, 300);
    sched_done(&s, step(&s, 0, 0, 1, 0), 0, 0);
    step(&s, 50, GAME_A, 1, 0);
    CHECK(step(&s, 60, 0, 1, 1).kind == SCHED_NONE);
    CHECK(step(&s, 500, 0, 1, 1).kind == SCHED_NONE);
    a = step(&s, 501, 0, 1, 0);
    CHECK(a.kind == SCHED_SYNC_TITLE && a.tid == GAME_A);

    SECTION("two games closed while offline are both synced, in order, once online");
    sched_init(&s, 0, 5, 300);
    sched_done(&s, step(&s, 0, 0, 1, 0), 0, 0);
    step(&s, 10, GAME_A, 0, 0); step(&s, 20, 0, 0, 0);
    step(&s, 30, GAME_B, 0, 0); step(&s, 40, 0, 0, 0);
    CHECK(s.npending == 2);
    CHECK(step(&s, 1000, 0, 0, 0).kind == SCHED_NONE);
    a = step(&s, 1001, 0, 1, 0);
    CHECK(a.kind == SCHED_SYNC_TITLE && a.tid == GAME_A);
    sched_done(&s, a, 1002, 0);
    a = step(&s, 1003, 0, 1, 0);
    CHECK(a.kind == SCHED_SYNC_TITLE && a.tid == GAME_B);

    SECTION("same game closing twice keeps one queue entry with a fresh countdown");
    sched_init(&s, 0, 5, 0);
    sched_done(&s, step(&s, 0, 0, 1, 0), 0, 0);
    step(&s, 10, GAME_A, 1, 0); step(&s, 20, 0, 0, 0);
    step(&s, 21, GAME_A, 1, 0); step(&s, 30, 0, 0, 0);
    CHECK(s.npending == 1 && s.pending[0].due == 35);

    SECTION("a full pass that finishes covers games that closed before it");
    sched_init(&s, 100, 5, 300);
    step(&s, 10, GAME_A, 1, 0); step(&s, 20, 0, 1, 0);
    CHECK(s.npending == 1);
    CHECK(step(&s, 30, 0, 1, 0).kind == SCHED_NONE);           /* title is due, but nothing runs before boot_delay */
    CHECK(step(&s, 100, 0, 1, 0).kind == SCHED_SYNC_ALL);
    sched_done(&s, step(&s, 100, 0, 1, 0), 110, 0);
    CHECK(s.npending == 0);

    SECTION("sync now: a full pass is queued, but still waits for the game to close");
    sched_init(&s, 0, 5, 300);
    sched_done(&s, step(&s, 0, 0, 1, 0), 0, 0);
    step(&s, 10, GAME_A, 1, 0);
    sched_request_full(&s, 11);
    CHECK(step(&s, 12, GAME_A, 1, 0).kind == SCHED_NONE);
    CHECK(step(&s, 20, 0, 1, 0).kind == SCHED_SYNC_ALL);

    SECTION("a failed probe retries soon; a good one waits the full interval");
    sched_init(&s, 0, 5, 300);
    sched_done(&s, step(&s, 0, 0, 1, 0), 0, 0);
    a = step(&s, 300, 0, 1, 0);
    sched_done(&s, a, 300, 1);
    CHECK(step(&s, 329, 0, 1, 0).kind == SCHED_NONE);
    CHECK(step(&s, 330, 0, 1, 0).kind == SCHED_SYNC_CHANGES);

    SECTION("changing the interval takes effect without restarting");
    sched_init(&s, 0, 5, 3600);
    sched_done(&s, step(&s, 0, 0, 1, 0), 0, 0);
    sched_configure(&s, 5, 60, 100);
    CHECK(step(&s, 159, 0, 1, 0).kind == SCHED_NONE);
    CHECK(step(&s, 160, 0, 1, 0).kind == SCHED_SYNC_CHANGES);

    SECTION("pending queue is bounded");
    sched_init(&s, 0, 5, 0);
    sched_done(&s, step(&s, 0, 0, 1, 0), 0, 0);
    {
        int i;
        for (i = 0; i < 20; i++) {
            step(&s, 10 + i * 2, 0x0100000000000000ULL + (uint64_t)i, 1, 0);
            step(&s, 11 + i * 2, 0, 0, 0);
        }
        CHECK(s.npending == SCHED_MAX_PENDING);
    }

    printf("\n%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
