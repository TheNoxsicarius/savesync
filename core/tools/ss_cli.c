/* Command-line sync client: lets you exercise the engine + HTTP transport
 * from a PC against a real hub before porting to a console.
 *
 *   ss_cli <host> <port> <token|-> <device> <key> <work_dir> <state_dir> [hub|local|newest]
 */
#include "savesync.h"
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv) {
    ss_http_cfg hc;
    ss_config cfg;
    ss_result r;
    ss_transport t;
    int rc;
    if (argc < 8) {
        fprintf(stderr, "usage: %s host port token|- device key work_dir state_dir [hub|local|newest]\n", argv[0]);
        return 2;
    }
    memset(&hc, 0, sizeof hc);
    strncpy(hc.host, argv[1], sizeof hc.host - 1);
    strncpy(hc.port, argv[2], sizeof hc.port - 1);
    if (strcmp(argv[3], "-")) strncpy(hc.token, argv[3], sizeof hc.token - 1);
    memset(&cfg, 0, sizeof cfg);
    cfg.device = argv[4];
    cfg.keep_backups = 3;
    cfg.policy = SS_POLICY_HUB_WINS;
    if (argc > 8) {
        if (!strcmp(argv[8], "local")) cfg.policy = SS_POLICY_LOCAL_WINS;
        else if (!strcmp(argv[8], "newest")) cfg.policy = SS_POLICY_NEWEST;
    }
    t = ss_http_transport(&hc);
    rc = ss_sync_title(&t, &cfg, argv[5], argv[6], argv[7], &r);
    if (rc != SS_OK) {
        fprintf(stderr, "sync failed: %s (%d)\n", ss_strerror(rc), rc);
        return 1;
    }
    {
        static const char *names[] = {"nothing", "push", "pull", "adopt", "conflict"};
        printf("action=%s winner=%s version=%u up=%zu down=%zu deleted=%zu backed_up=%d\n",
               names[r.action],
               r.action == SS_CONFLICT ? names[r.conflict_winner] : "-",
               (unsigned)r.version, r.files_up, r.files_down, r.files_deleted,
               r.backed_up);
    }
    return 0;
}
