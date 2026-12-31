/* Runs the app passes on a PC with a scripted answer to conflict prompts.
 *   host_driver <config> <pull|push|skip|none> [all|changes|title:<16hex>] */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "app.h"

static const char *mode;
static int asks;

static void log_line(void *u, const char *line) { (void)u; printf("%s\n", line); }

static ss_action ask(void *u, const char *label, ss_manifest *l, ss_manifest *h) {
    (void)u;
    asks++;
    printf("  ASKED about %s (local %zu files, hub v%u %zu files)\n", label, l->n,
           (unsigned)h->version, h->n);
    if (!strcmp(mode, "pull")) return SS_PULL;
    if (!strcmp(mode, "push")) return SS_PUSH;
    return SS_NOTHING;
}

/* SS_STOP_AFTER=n: a "game launches" after n saves */
static int stop_after(void *u) {
    static int asked;
    const char *n = getenv("SS_STOP_AFTER");
    (void)u;
    return n && asked++ >= atoi(n);
}

int main(int argc, char **argv) {
    app_ui ui;
    app_summary s;
    int rc;
    if (argc < 3) return 2;
    mode = argv[2];
    memset(&ui, 0, sizeof ui);
    ui.log = log_line;
    ui.should_stop = stop_after;
    if (strcmp(mode, "none")) ui.ask_conflict = ask;
    {   /* passes may be chained with '+' inside ONE process, like the background module does */
        char passes[256], *tok, *sv = NULL;
        int n = 0;
        snprintf(passes, sizeof passes, "%s", argc > 3 ? argv[3] : "all");
        rc = 0;
        for (tok = strtok_r(passes, "+", &sv); tok && rc == 0; tok = strtok_r(NULL, "+", &sv)) {
            if (n++) printf("--next pass--\n");
            if (!strcmp(tok, "all")) rc = app_run(argv[1], &ui, &s);
            else if ((rc = app_init(argv[1], &ui)) == 0) {
                if (!strcmp(tok, "profiles")) {
                    char nk[8][40]; int i, n = app_list_profiles(nk, 8);
                    for (i = 0; i < n; i++) printf("PROFILE %s\n", nk[i]);
                } else if (!strcmp(tok, "games")) {
                    app_game g[32]; unsigned e = 0; int i, n = app_list_games(g, 32, &e);
                    if (n < 0) printf("GAMES-ERR 0x%X\n", e);
                    for (i = 0; i < n; i++) printf("GAME %016llX %s\n", (unsigned long long)g[i].tid, g[i].name);
                } else if (!strncmp(tok, "testconn=", 9)) {
                    char h[64] = "", p[16] = "", t[64] = "", m[256];
                    sscanf(tok + 9, "%63[^:]:%15[^:]:%63s", h, p, t);
                    printf("TESTCONN rc=%d %s\n", app_test_connection(h, p, t, m, sizeof m), m);
                } else if (!strcmp(tok, "changes")) rc = app_sync_hub_changes(&ui, &s);
                else if (!strncmp(tok, "title:", 6)) rc = app_sync_title(strtoull(tok + 6, NULL, 16), &ui, &s);
                else rc = -1;
            }
        }
    }
    printf("SUMMARY rc=%d synced=%d unchanged=%d skipped=%d failed=%d retry=%d asks=%d\n", rc,
           s.synced, s.unchanged, s.skipped, s.failed, s.retry, asks);
    return rc == 0 ? 0 : 1;
}
