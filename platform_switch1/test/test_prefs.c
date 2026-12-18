#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "prefs.h"

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("  FAIL line %d: %s\n", __LINE__, #c); } } while (0)
#define SECTION(n) printf("- %s\n", n)

static int parse(const char *text, prefs_t *p, int strict, char *err) {
    char *copy = strdup(text);
    int rc = prefs_parse(copy, p, strict, err, 160);
    free(copy);
    return rc;
}

int main(void) {
    prefs_t p, q;
    char err[160] = "";
    char *out;

    SECTION("defaults and an empty file");
    CHECK(parse("", &p, 0, err) == 0);
    CHECK(!strcmp(p.port, "8484") && p.keep_backups == 3 && p.interval_min == 5 && p.boot_delay_s == 60 && p.exit_delay_s == 5);
    CHECK(p.policy == PREFS_POL_ASK && p.ntitles == 0 && p.nexcl == 0 && p.nusers == 0);
    CHECK(parse("", &p, 1, err) == -1 && strstr(err, "host is required"));

    SECTION("a full config parses");
    CHECK(parse("# comment\n; also comment\nhost = 192.168.1.10\nport = 9000\ntoken = s3cret\n"
                "device = switch1-bedroom\npolicy = hub\nkeep_backups = 7\ninterval = 15\nboot_delay = 30\nexit_delay = 9\n"
                "title = 0100ABCD01234000 Some Game\nexclude = 0100000000010000 Big One\nuser = Alex|Alex Main\n", &p, 1, err) == 0);
    CHECK(!strcmp(p.host, "192.168.1.10") && !strcmp(p.port, "9000") && !strcmp(p.token, "s3cret") && !strcmp(p.device, "switch1-bedroom"));
    CHECK(p.policy == PREFS_POL_HUB && p.keep_backups == 7 && p.interval_min == 15 && p.boot_delay_s == 30 && p.exit_delay_s == 9);
    CHECK(p.ntitles == 1 && p.titles[0].tid == 0x0100ABCD01234000ULL && !strcmp(p.titles[0].name, "Some Game"));
    CHECK(p.nexcl == 1 && p.excl[0].tid == 0x0100000000010000ULL && !strcmp(p.excl[0].name, "Big One"));
    CHECK(p.nusers == 1 && !strcmp(p.users[0].nick, "Alex") && !strcmp(p.users[0].alias, "alex_main"));  /* sanitised + lowercased */

    SECTION("keep_backups 0 still means the default");
    CHECK(parse("host=h\ndevice=d\nkeep_backups=0\n", &p, 1, err) == 0 && p.keep_backups == 3);

    SECTION("bad input is rejected with a useful message");
    CHECK(parse("host=h\ndevice=d\nbogus=1\n", &p, 1, err) == -1 && strstr(err, "unknown key 'bogus'"));
    CHECK(parse("host=h\ndevice=d\npolicy=maybe\n", &p, 1, err) == -1 && strstr(err, "policy must be"));
    CHECK(parse("host=h\ndevice=d\ntitle=12345\n", &p, 1, err) == -1 && strstr(err, "16-digit"));
    CHECK(parse("host=h\ndevice=d\ninterval=2000\n", &p, 1, err) == -1 && strstr(err, "interval"));
    CHECK(parse("host=h\ndevice=d\nexit_delay=0\n", &p, 1, err) == -1 && strstr(err, "exit_delay"));
    CHECK(parse("host=h\nthis is not a pair\n", &p, 1, err) == -1 && strstr(err, "expected key=value"));
    CHECK(parse("host=h\ndevice=d e\n", &p, 1, err) == -1 && strstr(err, "device may only"));
    CHECK(parse("host=h\ndevice=bad name!\n", &p, 1, err) == -1 && strstr(err, "device may only"));
    CHECK(parse("host=h\ndevice=d\nuser=nobar\n", &p, 1, err) == -1 && strstr(err, "Nickname|alias"));

    SECTION("field checks");
    CHECK(prefs_check_host("192.168.1.5", err, 160) == 0 && prefs_check_host("hub.local", err, 160) == 0);
    CHECK(prefs_check_host("", err, 160) == -1 && prefs_check_host("a b", err, 160) == -1);
    CHECK(prefs_check_host("1.2.3.4:8484", err, 160) == -1 && strstr(err, "port"));
    CHECK(prefs_check_host("http://x", err, 160) == -1);
    CHECK(prefs_check_port("8484", err, 160) == 0 && prefs_check_port("1", err, 160) == 0 && prefs_check_port("65535", err, 160) == 0);
    CHECK(prefs_check_port("0", err, 160) == -1 && prefs_check_port("65536", err, 160) == -1 && prefs_check_port("", err, 160) == -1 && prefs_check_port("80a", err, 160) == -1);
    { char longhost[200]; memset(longhost, 'a', 128); longhost[128] = 0;
      CHECK(prefs_check_host(longhost, err, 160) == -1 && strstr(err, "127"));
      longhost[127] = 0; CHECK(prefs_check_host(longhost, err, 160) == 0); }
    CHECK(prefs_check_port("000008484", err, 160) == -1 && prefs_check_port("08484", err, 160) == 0);
    CHECK(prefs_check_device("switch1-bedroom_2.x", err, 160) == 0 && prefs_check_device("", err, 160) == -1 && prefs_check_device("a b", err, 160) == -1);
    CHECK(prefs_check_token("", err, 160) == 0 && prefs_check_token("abc123", err, 160) == 0);
    CHECK(prefs_check_token(" lead", err, 160) == -1 && prefs_check_token("trail ", err, 160) == -1 && prefs_check_token("a\nb", err, 160) == -1);

    SECTION("render: round trip keeps every field");
    CHECK(parse("host=hub\nport=9000\ntoken=t\ndevice=dev\npolicy=local\nkeep_backups=9\ninterval=0\nboot_delay=15\nexit_delay=20\n"
                "title=0100000000000001 One\ntitle=0100000000000002\nexclude=0100000000000003 Three\nuser=Alex|alex\nuser=Sam Smith|sam\n", &p, 1, err) == 0);
    out = prefs_render(NULL, &p);
    CHECK(out != NULL);
    CHECK(parse(out, &q, 1, err) == 0 && prefs_equal(&p, &q));
    free(out);

    SECTION("render: comments and unknown layout survive; values are updated in place");
    {
        const char *old = "# my hub\nhost = old-host\n\n# secret below\ntoken = oldtoken\nhost = duplicate-host\ndevice = dev1\n"
                          "exclude = 0100000000000009 Old\nuser = Zed|zed\n# trailing note\n";
        char *t;
        CHECK(parse(old, &p, 1, err) == 0);
        strcpy(p.host, "new-host"); strcpy(p.token, "newtoken");
        p.nexcl = 0; p.nusers = 0;
        t = prefs_render(old, &p);
        CHECK(strstr(t, "# my hub\n") && strstr(t, "# secret below\n") && strstr(t, "# trailing note\n"));
        CHECK(strstr(t, "host = new-host\n") && strstr(t, "token = newtoken\n") && strstr(t, "device = dev1\n"));
        CHECK(!strstr(t, "old-host") && !strstr(t, "duplicate-host"));      /* duplicate key dropped */
        CHECK(!strstr(t, "exclude") && !strstr(t, "user"));                 /* removed lists are gone */
        CHECK(strstr(t, "host = new-host") < strstr(t, "token = newtoken")); /* same order as before */
        free(t);
    }

    SECTION("render: defaults are omitted unless the file already had the key; and it is stable");
    {
        char *a, *b;
        prefs_defaults(&p);
        strcpy(p.host, "h"); strcpy(p.device, "d");
        a = prefs_render(NULL, &p);
        CHECK(!strstr(a, "interval") && !strstr(a, "policy") && !strstr(a, "keep_backups") && !strstr(a, "port") && !strstr(a, "token"));
        CHECK(strstr(a, "host = h\n") && strstr(a, "device = d\n"));
        p.interval_min = 30;
        b = prefs_render(a, &p);
        CHECK(strstr(b, "interval = 30\n"));
        p.interval_min = PREFS_DEF_INTERVAL;                                  /* back to default: key was present, stays */
        free(a);
        a = prefs_render(b, &p);
        CHECK(strstr(a, "interval = 5\n"));
        free(b);
        b = prefs_render(a, &p);
        CHECK(strcmp(a, b) == 0);                                              /* rendering twice changes nothing */
        free(a); free(b);
    }

    SECTION("render: long comment lines and no trailing newline are handled");
    {
        char long_line[700], old[800], *t;
        memset(long_line, 'x', sizeof long_line - 1); long_line[0] = '#'; long_line[sizeof long_line - 1] = 0;
        snprintf(old, sizeof old, "%s\nhost = h\ndevice = d", long_line);
        CHECK(parse(old, &p, 1, err) == 0);
        t = prefs_render(old, &p);
        CHECK(t && strstr(t, "host = h\n") && strstr(t, "device = d\n"));
        free(t);
    }

    SECTION("validate");
    prefs_defaults(&p);
    CHECK(prefs_validate(&p, err, 160) == -1 && strstr(err, "hub"));
    strcpy(p.host, "h"); CHECK(prefs_validate(&p, err, 160) == -1 && strstr(err, "name"));
    strcpy(p.device, "d"); CHECK(prefs_validate(&p, err, 160) == 0);
    p.exit_delay_s = 0; CHECK(prefs_validate(&p, err, 160) == -1);
    p.exit_delay_s = 5; p.keep_backups = 99; CHECK(prefs_validate(&p, err, 160) == -1);

    SECTION("alias");
    { char a[48];
      prefs_alias_from("Alex", a, sizeof a); CHECK(!strcmp(a, "alex"));
      prefs_alias_from("ÄLEX!", a, sizeof a); CHECK(a[0] == '_' && strlen(a) >= 1);
      prefs_alias_from(".hidden", a, sizeof a); CHECK(a[0] == '_');
      prefs_alias_from("", a, sizeof a); CHECK(!strcmp(a, "_")); }

    SECTION("games: exclude mode");
    prefs_defaults(&p);
    CHECK(prefs_game_enabled(&p, 1));
    prefs_set_game(&p, 1, "One", 0); CHECK(!prefs_game_enabled(&p, 1) && p.nexcl == 1 && p.ntitles == 0);
    prefs_set_game(&p, 1, "One", 0); CHECK(p.nexcl == 1);                     /* idempotent */
    prefs_set_game(&p, 1, "One", 1); CHECK(prefs_game_enabled(&p, 1) && p.nexcl == 0);

    SECTION("games: allowlist mode");
    prefs_defaults(&p);
    p.ntitles = 1; p.titles[0].tid = 7;
    CHECK(prefs_game_enabled(&p, 7) && !prefs_game_enabled(&p, 8));
    prefs_set_game(&p, 8, "Eight", 1); CHECK(prefs_game_enabled(&p, 8) && p.ntitles == 2 && p.nexcl == 0);
    prefs_set_game(&p, 7, "Seven", 0); CHECK(!prefs_game_enabled(&p, 7) && p.ntitles == 1);

    SECTION("profiles: default = everyone, no user= lines written");
    {
        const char nicks[3][40] = {"Alex", "Sam", "Kid"};
        prefs_profile rows[3];
        prefs_defaults(&p);
        prefs_profiles_get(&p, nicks, 3, rows);
        CHECK(rows[0].enabled && rows[1].enabled && rows[2].enabled && !strcmp(rows[1].alias, "sam"));
        CHECK(prefs_profiles_apply(&p, rows, 3) == 0 && p.nusers == 0);

        rows[2].enabled = 0;                                                   /* stop syncing Kid */
        CHECK(prefs_profiles_apply(&p, rows, 3) == 0 && p.nusers == 2);
        prefs_profiles_get(&p, nicks, 3, rows);
        CHECK(rows[0].enabled && rows[1].enabled && !rows[2].enabled);

        strcpy(rows[0].alias, "alex_main");                                    /* custom shared name */
        CHECK(prefs_profiles_apply(&p, rows, 3) == 0);
        prefs_profiles_get(&p, nicks, 3, rows);
        CHECK(!strcmp(rows[0].alias, "alex_main"));

        rows[0].enabled = rows[1].enabled = rows[2].enabled = 0;
        CHECK(prefs_profiles_apply(&p, rows, 3) == -1);                        /* can't sync nothing */
    }
    SECTION("profiles: mappings for profiles not on this console are preserved");
    {
        const char nicks[1][40] = {"Alex"};
        prefs_profile rows[1];
        prefs_defaults(&p);
        p.nusers = 2;
        strcpy(p.users[0].nick, "Alex"); strcpy(p.users[0].alias, "alex");
        strcpy(p.users[1].nick, "GoneGuest"); strcpy(p.users[1].alias, "guest");
        prefs_profiles_get(&p, nicks, 1, rows);
        CHECK(prefs_profiles_apply(&p, rows, 1) == 0);
        CHECK(p.nusers == 2 && !strcmp(p.users[1].nick, "GoneGuest"));
    }

    SECTION("equality");
    prefs_defaults(&p); prefs_defaults(&q);
    CHECK(prefs_equal(&p, &q));
    strcpy(p.host, "x"); CHECK(!prefs_equal(&p, &q));
    strcpy(q.host, "x"); strcpy(q.host, "x"); CHECK(prefs_equal(&p, &q));
    strcpy(p.host, "longer-host"); strcpy(p.host, "x");                        /* stale bytes after NUL must not matter */
    CHECK(prefs_equal(&p, &q));

    printf("\n%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
