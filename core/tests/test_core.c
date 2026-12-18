#define _POSIX_C_SOURCE 200809L
#include "savesync.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utime.h>

static int g_fail = 0, g_checks = 0;
#define CHECK(c)                                                          \
    do {                                                                  \
        g_checks++;                                                       \
        if (!(c)) {                                                       \
            g_fail++;                                                     \
            printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #c);         \
        }                                                                 \
    } while (0)
#define SECTION(n) printf("- %s\n", n)

/* ---- helpers ----------------------------------------------------------- */
static char g_root[256];

static void mkparent(const char *f) {
    char b[1024];
    char *s;
    strcpy(b, f);
    s = strrchr(b, '/');
    if (s) { *s = 0; ss_mkdirs(b); }
}
static void put(const char *dir, const char *rel, const char *content) {
    char p[1024];
    FILE *f;
    snprintf(p, sizeof p, "%s/%s", dir, rel);
    mkparent(p);
    f = fopen(p, "wb");
    fwrite(content, 1, strlen(content), f);
    fclose(f);
}
static int has(const char *dir, const char *rel, const char *content) {
    char p[1024], *buf = NULL;
    size_t len;
    int ok;
    snprintf(p, sizeof p, "%s/%s", dir, rel);
    if (ss_read_file(p, &buf, &len) != SS_OK) return 0;
    ok = strcmp(buf, content) == 0;
    free(buf);
    return ok;
}
static int absent(const char *dir, const char *rel) {
    char p[1024];
    snprintf(p, sizeof p, "%s/%s", dir, rel);
    return !ss_file_exists(p);
}
static void touch_all(const char *dir, long t) {
    ss_manifest m;
    size_t i;
    struct utimbuf ub;
    ub.actime = ub.modtime = (time_t)t;
    ss_scan_dir(dir, &m);
    for (i = 0; i < m.n; i++) {
        char p[1024];
        snprintf(p, sizeof p, "%s/%s", dir, m.e[i].path);
        utime(p, &ub);
    }
    ss_manifest_free(&m);
}
static int count_entries(const char *dir) {
    DIR *d = opendir(dir);
    struct dirent *de;
    int n = 0;
    if (!d) return 0;
    while ((de = readdir(d)))
        if (strcmp(de->d_name, ".") && strcmp(de->d_name, "..")) n++;
    closedir(d);
    return n;
}

/* ---- mock hub with the real hub's commit semantics --------------------- */
typedef struct {
    ss_manifest hist[64]; /* hist[v] for v in 1..nver */
    uint32_t nver;
    char blobdir[300];
    int64_t now;
    int get_manifest_calls, commit_calls, put_calls;
    /* fault injection */
    char corrupt_hash[SS_HASH_HEX];
    int interfere_once;
    const char *interfere_content;
} mock_hub;

static void mock_blob_path(mock_hub *h, const char *hash, char *out) {
    snprintf(out, 400, "%s/%s", h->blobdir, hash);
}

static int mock_get_manifest(void *u, const char *key, ss_manifest *out) {
    mock_hub *h = (mock_hub *)u;
    (void)key;
    h->get_manifest_calls++;
    if (h->nver == 0) { ss_manifest_init(out); return SS_OK; }
    return ss_manifest_copy(out, &h->hist[h->nver]);
}

static int mock_commit_raw(mock_hub *h, ss_manifest *m, uint32_t base,
                           const char *device, uint32_t *newv, ss_manifest *out) {
    size_t i;
    if (base != h->nver) {
        if (h->nver) ss_manifest_copy(out, &h->hist[h->nver]);
        return SS_E_CONFLICT;
    }
    {
        int missing = 0;
        ss_manifest miss;
        ss_manifest_init(&miss);
        for (i = 0; i < m->n; i++) {
            char p[400];
            mock_blob_path(h, m->e[i].hash, p);
            if (!ss_file_exists(p) && !ss_manifest_find_hash(&miss, m->e[i].hash)) {
                ss_manifest_add(&miss, "", 0, m->e[i].hash);
                missing = 1;
            }
        }
        if (missing) {
            ss_manifest_free(out);
            *out = miss;
            return SS_E_MISSING;
        }
        ss_manifest_free(&miss);
    }
    h->nver++;
    ss_manifest_copy(&h->hist[h->nver], m);
    h->hist[h->nver].version = h->nver;
    h->hist[h->nver].updated = h->now;
    strncpy(h->hist[h->nver].device, device, 64);
    *newv = h->nver;
    return SS_OK;
}

static int mock_commit(void *u, const char *key, ss_manifest *m, uint32_t base,
                       const char *device, uint32_t *newv, ss_manifest *out) {
    mock_hub *h = (mock_hub *)u;
    (void)key;
    h->commit_calls++;
    if (h->interfere_once) { /* another device sneaks in first */
        ss_manifest other, junk;
        size_t i;
        char hash[SS_HASH_HEX], p[400];
        uint32_t nv;
        h->interfere_once = 0;
        ss_sha256_hex(h->interfere_content, strlen(h->interfere_content), hash);
        mock_blob_path(h, hash, p);
        {
            FILE *f = fopen(p, "wb");
            fwrite(h->interfere_content, 1, strlen(h->interfere_content), f);
            fclose(f);
        }
        ss_manifest_init(&other);
        ss_manifest_init(&junk);
        if (h->nver)
            for (i = 0; i < h->hist[h->nver].n; i++) {
                ss_entry *e = &h->hist[h->nver].e[i];
                if (strcmp(e->path, "slot0.dat") == 0)
                    ss_manifest_add(&other, e->path, strlen(h->interfere_content), hash);
                else
                    ss_manifest_add(&other, e->path, e->size, e->hash);
            }
        mock_commit_raw(h, &other, h->nver, "dev-c", &nv, &junk);
        ss_manifest_free(&other);
        ss_manifest_free(&junk);
    }
    return mock_commit_raw(h, m, base, device, newv, out);
}

static int mock_put_blob(void *u, const char *hash, const char *src, uint64_t size) {
    mock_hub *h = (mock_hub *)u;
    char got[SS_HASH_HEX], p[400];
    uint64_t sz;
    (void)size;
    h->put_calls++;
    if (ss_sha256_file(src, got, &sz) != SS_OK || strcmp(got, hash) != 0)
        return SS_ERR_NET; /* hub rejects hash mismatch */
    mock_blob_path(h, hash, p);
    return ss_copy_file(src, p);
}

static int mock_get_blob(void *u, const char *hash, const char *dst) {
    mock_hub *h = (mock_hub *)u;
    char p[400];
    if (h->corrupt_hash[0] && strcmp(h->corrupt_hash, hash) == 0) {
        FILE *f = fopen(dst, "wb");
        fputs("garbage", f);
        fclose(f);
        return SS_OK;
    }
    mock_blob_path(h, hash, p);
    if (!ss_file_exists(p)) return SS_ERR_NET;
    return ss_copy_file(p, dst);
}

static ss_transport mock_transport(mock_hub *h) {
    ss_transport t;
    t.user = h;
    t.get_manifest = mock_get_manifest;
    t.commit = mock_commit;
    t.put_blob = mock_put_blob;
    t.get_blob = mock_get_blob;
    t.list_titles = NULL;
    return t;
}

/* ---- device wrapper ---------------------------------------------------- */
typedef struct {
    char name[16], work[300], state[300];
    ss_config cfg;
} device;

static void dev_init(device *d, const char *name, ss_policy pol) {
    snprintf(d->name, sizeof d->name, "%s", name);
    snprintf(d->work, sizeof d->work, "%s/%s/work", g_root, name);
    snprintf(d->state, sizeof d->state, "%s/%s/state", g_root, name);
    ss_mkdirs(d->work);
    memset(&d->cfg, 0, sizeof d->cfg);   /* ss_config must be zero-initialised */
    d->cfg.device = d->name;
    d->cfg.policy = pol;
    d->cfg.keep_backups = 3;
    d->cfg.allow_empty_push = 0;
}
static int dev_sync(device *d, mock_hub *h, ss_result *r) {
    ss_transport t = mock_transport(h);
    return ss_sync_title(&t, &d->cfg, "0100TEST_alex", d->work, d->state, r);
}

/* ---- unit tests -------------------------------------------------------- */
static void test_sha256(void) {
    char hex[SS_HASH_HEX];
    ss_sha256_ctx c;
    uint8_t d[32];
    int i;
    SECTION("sha256 known vectors");
    ss_sha256_hex("abc", 3, hex);
    CHECK(!strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    ss_sha256_hex("", 0, hex);
    CHECK(!strcmp(hex, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
    ss_sha256_hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", 56, hex);
    CHECK(!strcmp(hex, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"));
    ss_sha256_init(&c);
    for (i = 0; i < 1000000; i++) ss_sha256_update(&c, "a", 1);
    ss_sha256_final(&c, d);
    {
        char out[65];
        static const char *hx = "0123456789abcdef";
        for (i = 0; i < 32; i++) { out[i*2] = hx[d[i]>>4]; out[i*2+1] = hx[d[i]&15]; }
        out[64] = 0;
        CHECK(!strcmp(out, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"));
    }
}

static void test_paths(void) {
    static const char *good[] = {"a", "a/b", "dir/sub/file.dat", "a b/c d", "..a", "a..", ".hidden"};
    static const char *bad[] = {"", "/a", "a/", "a//b", ".", "..", "a/./b", "a/../b",
                                "../a", "a\\b", "a\nb", "a/..", "./a"};
    size_t i;
    SECTION("path validation");
    for (i = 0; i < sizeof good / sizeof *good; i++) CHECK(ss_valid_path(good[i]));
    for (i = 0; i < sizeof bad / sizeof *bad; i++) {
        if (ss_valid_path(bad[i])) printf("  accepted bad path: '%s'\n", bad[i]);
        CHECK(!ss_valid_path(bad[i]));
    }
}

static void test_manifest(void) {
    ss_manifest m, p, w, d, a, b;
    char *text;
    size_t len;
    char h1[SS_HASH_HEX], h2[SS_HASH_HEX], h3[SS_HASH_HEX];
    SECTION("manifest serialize/parse/diff");
    ss_sha256_hex("1", 1, h1); ss_sha256_hex("2", 1, h2); ss_sha256_hex("3", 1, h3);
    ss_manifest_init(&m);
    ss_manifest_add(&m, "z/last.bin", 10, h1);
    ss_manifest_add(&m, "has space/f g.dat", 5, h2);
    ss_manifest_add(&m, "a.dat", 0, h3);
    m.version = 7; m.updated = 1700000000; strcpy(m.device, "dev-x");
    text = ss_manifest_serialize(&m, NULL, &len);
    CHECK(text && len == strlen(text));
    CHECK(ss_manifest_parse(text, len, &p) == SS_OK);
    CHECK(p.version == 7 && p.updated == 1700000000 && !strcmp(p.device, "dev-x"));
    CHECK(p.n == 3 && ss_manifest_equal(&m, &p));
    CHECK(ss_manifest_find(&p, "has space/f g.dat") != NULL);
    CHECK(ss_manifest_find(&p, "nope") == NULL);
    free(text);

    {   /* hostile / malformed input */
        char bad[200];
        ss_manifest x;
        snprintf(bad, sizeof bad, "%s 1 ../evil\n", h1);
        CHECK(ss_manifest_parse(bad, strlen(bad), &x) == SS_ERR_PROTO);
        snprintf(bad, sizeof bad, "%s 1 a\n%s 2 a\n", h1, h2);
        CHECK(ss_manifest_parse(bad, strlen(bad), &x) == SS_ERR_PROTO);
        snprintf(bad, sizeof bad, "%s x a\n", h1);
        CHECK(ss_manifest_parse(bad, strlen(bad), &x) != SS_OK || x.n == 0);
        ss_manifest_free(&x);
        snprintf(bad, sizeof bad, "future-header yes\nversion 2\n");
        CHECK(ss_manifest_parse(bad, strlen(bad), &x) == SS_OK && x.version == 2);
        ss_manifest_free(&x);
    }

    ss_manifest_init(&a); ss_manifest_init(&b);
    ss_manifest_add(&a, "keep", 1, h1);
    ss_manifest_add(&a, "change", 1, h1);
    ss_manifest_add(&a, "gone", 1, h1);
    ss_manifest_add(&b, "keep", 1, h1);
    ss_manifest_add(&b, "change", 1, h2);
    ss_manifest_add(&b, "new", 1, h3);
    ss_manifest_diff(&a, &b, &w, &d);
    CHECK(w.n == 2 && !strcmp(w.e[0].path, "change") && !strcmp(w.e[1].path, "new"));
    CHECK(d.n == 1 && !strcmp(d.e[0].path, "gone"));

    {   /* hash list */
        char hl[200];
        ss_manifest x;
        snprintf(hl, sizeof hl, "%s\n%s\n", h1, h2);
        CHECK(ss_hashlist_parse(hl, strlen(hl), &x) == SS_OK && x.n == 2);
        ss_manifest_free(&x);
        CHECK(ss_hashlist_parse("zzz\n", 4, &x) == SS_ERR_PROTO);
    }
    ss_manifest_free(&m); ss_manifest_free(&p); ss_manifest_free(&w);
    ss_manifest_free(&d); ss_manifest_free(&a); ss_manifest_free(&b);
}

static ss_manifest mk(uint32_t ver, int64_t updated, const char *c1, const char *c2) {
    ss_manifest m;
    char h[SS_HASH_HEX];
    ss_manifest_init(&m);
    m.version = ver; m.updated = updated;
    if (c1) { ss_sha256_hex(c1, strlen(c1), h); ss_manifest_add(&m, "f1", strlen(c1), h); }
    if (c2) { ss_sha256_hex(c2, strlen(c2), h); ss_manifest_add(&m, "f2", strlen(c2), h); }
    return m;
}

static void test_decide(void) {
    ss_manifest base, loc, hub;
    ss_decision d;
    SECTION("decision table");

    base = mk(0, 0, NULL, NULL); loc = mk(0, 0, NULL, NULL); hub = mk(0, 0, NULL, NULL);
    CHECK(ss_decide(&base, &loc, &hub, SS_POLICY_HUB_WINS).action == SS_NOTHING);
    ss_manifest_free(&loc); loc = mk(0, 5, "a", NULL);          /* first push */
    CHECK(ss_decide(&base, &loc, &hub, SS_POLICY_HUB_WINS).action == SS_PUSH);
    ss_manifest_free(&hub); hub = mk(1, 9, "a", NULL);          /* hub has it already */
    CHECK(ss_decide(&base, &loc, &hub, SS_POLICY_HUB_WINS).action == SS_ADOPT);
    ss_manifest_free(&loc); loc = mk(0, 5, "different", NULL);  /* new device, own save */
    d = ss_decide(&base, &loc, &hub, SS_POLICY_HUB_WINS);
    CHECK(d.action == SS_CONFLICT && d.winner == SS_PULL);
    d = ss_decide(&base, &loc, &hub, SS_POLICY_LOCAL_WINS);
    CHECK(d.action == SS_CONFLICT && d.winner == SS_PUSH);
    ss_manifest_free(&loc); loc = mk(0, 0, NULL, NULL);         /* new device, empty */
    CHECK(ss_decide(&base, &loc, &hub, SS_POLICY_HUB_WINS).action == SS_PULL);

    ss_manifest_free(&base); base = mk(1, 0, "a", NULL);        /* synced at v1 */
    ss_manifest_free(&loc); loc = mk(0, 5, "a", NULL);
    CHECK(ss_decide(&base, &loc, &hub, SS_POLICY_HUB_WINS).action == SS_NOTHING);
    ss_manifest_free(&loc); loc = mk(0, 50, "b", NULL);         /* local edit */
    CHECK(ss_decide(&base, &loc, &hub, SS_POLICY_HUB_WINS).action == SS_PUSH);
    ss_manifest_free(&hub); hub = mk(2, 40, "c", NULL);         /* both edited */
    d = ss_decide(&base, &loc, &hub, SS_POLICY_NEWEST);
    CHECK(d.action == SS_CONFLICT && d.winner == SS_PUSH);      /* local 50 > hub 40 */
    ss_manifest_free(&loc); loc = mk(0, 30, "b", NULL);
    d = ss_decide(&base, &loc, &hub, SS_POLICY_NEWEST);
    CHECK(d.action == SS_CONFLICT && d.winner == SS_PULL);      /* local 30 < hub 40 */
    ss_manifest_free(&loc); loc = mk(0, 0, "b", NULL);
    d = ss_decide(&base, &loc, &hub, SS_POLICY_NEWEST);
    CHECK(d.winner == SS_PULL);                                 /* unknown mtime: hub wins */
    ss_manifest_free(&loc); loc = mk(0, 99, NULL, NULL);        /* local wiped, hub moved */
    d = ss_decide(&base, &loc, &hub, SS_POLICY_LOCAL_WINS);
    CHECK(d.action == SS_CONFLICT && d.winner == SS_PULL);      /* never push "nothing" */
    ss_manifest_free(&base); ss_manifest_free(&loc); ss_manifest_free(&hub);
}

static void test_retention(void) {
    uint32_t ids[] = {3, 9, 1, 7, 5};
    uint8_t f[5];
    SECTION("retention");
    ss_retention_select(ids, 5, 2, f);
    CHECK(f[0] == 1 && f[1] == 0 && f[2] == 1 && f[3] == 0 && f[4] == 1);
    ss_retention_select(ids, 5, 10, f);
    CHECK(!f[0] && !f[1] && !f[2] && !f[3] && !f[4]);
}

/* ---- multi-device simulation ------------------------------------------- */
static void test_devices(void) {
    mock_hub *h = (mock_hub *)calloc(1, sizeof *h);
    device A, B, C, D, E, F, G;
    ss_result r;
    char p[600];
    int rc;

    snprintf(h->blobdir, sizeof h->blobdir, "%s/hub-blobs", g_root);
    ss_mkdirs(h->blobdir);
    h->now = 1000000000;
    dev_init(&A, "dev-a", SS_POLICY_HUB_WINS);
    dev_init(&B, "dev-b", SS_POLICY_NEWEST);
    dev_init(&C, "dev-c", SS_POLICY_HUB_WINS);

    SECTION("A pushes first save");
    put(A.work, "slot0.dat", "A-v1");
    put(A.work, "dir/meta.bin", "M1");
    rc = dev_sync(&A, h, &r);
    CHECK(rc == SS_OK && r.action == SS_PUSH && r.version == 1 && r.files_up == 2);
    CHECK(h->nver == 1);
    rc = dev_sync(&A, h, &r);
    CHECK(rc == SS_OK && r.action == SS_NOTHING && h->nver == 1);

    SECTION("B (new, empty) pulls");
    rc = dev_sync(&B, h, &r);
    CHECK(rc == SS_OK && r.action == SS_PULL && r.files_down == 2 && !r.backed_up);
    CHECK(has(B.work, "slot0.dat", "A-v1") && has(B.work, "dir/meta.bin", "M1"));
    rc = dev_sync(&B, h, &r);
    CHECK(rc == SS_OK && r.action == SS_NOTHING);

    SECTION("C (new, has its own save) -> conflict, hub wins, local backed up");
    put(C.work, "slot0.dat", "C-own");
    rc = dev_sync(&C, h, &r);
    CHECK(rc == SS_OK && r.action == SS_CONFLICT && r.conflict_winner == SS_PULL && r.backed_up);
    CHECK(has(C.work, "slot0.dat", "A-v1"));
    CHECK(has(C.state, "backups/b1/slot0.dat", "C-own"));

    SECTION("B edits + adds file, A follows");
    put(B.work, "slot0.dat", "B-v2");
    put(B.work, "new.bin", "NEW");
    rc = dev_sync(&B, h, &r);
    CHECK(rc == SS_OK && r.action == SS_PUSH && r.version == 2 && r.files_up == 2);
    rc = dev_sync(&A, h, &r);
    CHECK(rc == SS_OK && r.action == SS_PULL && r.files_down == 2 && r.backed_up);
    CHECK(has(A.work, "slot0.dat", "B-v2") && has(A.work, "new.bin", "NEW"));
    CHECK(has(A.work, "dir/meta.bin", "M1"));

    SECTION("deletion propagates");
    unlink((snprintf(p, sizeof p, "%s/new.bin", A.work), p));
    rc = dev_sync(&A, h, &r);
    CHECK(rc == SS_OK && r.action == SS_PUSH && r.version == 3 && r.files_up == 0);
    rc = dev_sync(&B, h, &r);
    CHECK(rc == SS_OK && r.action == SS_PULL && r.files_deleted == 1 && absent(B.work, "new.bin"));

    SECTION("offline conflict, NEWEST: B's edit is newer -> B wins, A's survives in hub history");
    put(A.work, "slot0.dat", "A-v4");
    h->now = 1000000000;
    rc = dev_sync(&A, h, &r);
    CHECK(rc == SS_OK && r.action == SS_PUSH && r.version == 4);
    put(B.work, "slot0.dat", "B-v4");
    touch_all(B.work, 1000000100);
    rc = dev_sync(&B, h, &r);
    CHECK(rc == SS_OK && r.action == SS_CONFLICT && r.conflict_winner == SS_PUSH && r.version == 5);
    {
        char ha[SS_HASH_HEX], hb[SS_HASH_HEX];
        const ss_entry *e4, *e5;
        ss_sha256_hex("A-v4", 4, ha);
        ss_sha256_hex("B-v4", 4, hb);
        e4 = ss_manifest_find(&h->hist[4], "slot0.dat");
        e5 = ss_manifest_find(&h->hist[5], "slot0.dat");
        CHECK(e4 && !strcmp(e4->hash, ha));   /* A's version still recoverable */
        CHECK(e5 && !strcmp(e5->hash, hb));
    }
    rc = dev_sync(&A, h, &r);
    CHECK(rc == SS_OK && r.action == SS_PULL && has(A.work, "slot0.dat", "B-v4"));

    SECTION("offline conflict, NEWEST: B's edit is older -> hub wins, B's edit backed up");
    put(A.work, "slot0.dat", "A-v6");
    h->now = 1000000200;
    rc = dev_sync(&A, h, &r);
    CHECK(rc == SS_OK && r.version == 6);
    put(B.work, "slot0.dat", "B-v6");
    touch_all(B.work, 1000000050);
    rc = dev_sync(&B, h, &r);
    CHECK(rc == SS_OK && r.action == SS_CONFLICT && r.conflict_winner == SS_PULL && r.backed_up);
    CHECK(has(B.work, "slot0.dat", "A-v6"));
    {
        /* newest backup holds B's discarded edit */
        char bdir[400];
        int found = 0, i;
        for (i = 1; i < 10 && !found; i++) {
            snprintf(bdir, sizeof bdir, "backups/b%d/slot0.dat", i);
            found = has(B.state, bdir, "B-v6");
        }
        CHECK(found);
    }

    SECTION("race: another device commits between our manifest fetch and commit");
    put(B.work, "slot0.dat", "B-v7");
    h->interfere_once = 1;
    h->interfere_content = "C-race";
    h->get_manifest_calls = h->commit_calls = 0;
    rc = dev_sync(&B, h, &r);
    CHECK(rc == SS_OK);
    /* commit #1 lost the race (409), round 2: commit #2 says blob missing, upload, commit #3 wins */
    CHECK(h->commit_calls == 3 && h->get_manifest_calls == 2);
    /* B's edit is newer than the hub's clock, so NEWEST lets it win and push on top */
    CHECK(r.action == SS_CONFLICT && r.conflict_winner == SS_PUSH);
    CHECK(has(B.work, "slot0.dat", "B-v7"));
    {
        /* the racing device's version is still in hub history, one below head */
        char hc[SS_HASH_HEX], hb[SS_HASH_HEX];
        const ss_entry *prev, *head;
        ss_sha256_hex("C-race", 6, hc);
        ss_sha256_hex("B-v7", 4, hb);
        prev = ss_manifest_find(&h->hist[h->nver - 1], "slot0.dat");
        head = ss_manifest_find(&h->hist[h->nver], "slot0.dat");
        CHECK(prev && !strcmp(prev->hash, hc));
        CHECK(head && !strcmp(head->hash, hb));
    }

    SECTION("corrupted download is rejected, live save untouched");
    dev_init(&D, "dev-d", SS_POLICY_HUB_WINS);
    {
        const ss_entry *e = ss_manifest_find(&h->hist[h->nver], "slot0.dat");
        strcpy(h->corrupt_hash, e->hash);
    }
    rc = dev_sync(&D, h, &r);
    CHECK(rc == SS_ERR_HASH);
    CHECK(absent(D.work, "slot0.dat"));
    snprintf(p, sizeof p, "%s/state.txt", D.state);
    CHECK(!ss_file_exists(p));
    h->corrupt_hash[0] = 0;
    rc = dev_sync(&D, h, &r);
    CHECK(rc == SS_OK && r.action == SS_PULL && r.version == h->nver);

    SECTION("interrupted pull resumes instead of looking like a local edit");
    dev_init(&E, "dev-e", SS_POLICY_LOCAL_WINS);   /* would push if it saw a local edit */
    rc = dev_sync(&E, h, &r);
    CHECK(rc == SS_OK && r.action == SS_PULL);
    put(E.work, "slot0.dat", "half-written-garbage");
    snprintf(p, sizeof p, "%s/pending", E.state);
    put(E.state, "pending", "version 1\n");
    {
        uint32_t before = h->nver;
        rc = dev_sync(&E, h, &r);
        CHECK(rc == SS_OK && r.action == SS_PULL && !r.backed_up && h->nver == before);
    }
    CHECK(!has(E.work, "slot0.dat", "half-written-garbage"));
    CHECK(!ss_file_exists(p));

    SECTION("wiped local save is not pushed");
    {
        ss_manifest m;
        size_t i;
        uint32_t before = h->nver;
        ss_scan_dir(A.work, &m);
        dev_sync(&A, h, &r);                       /* settle A first */
        ss_manifest_free(&m);
        ss_scan_dir(A.work, &m);
        for (i = 0; i < m.n; i++) {
            snprintf(p, sizeof p, "%s/%s", A.work, m.e[i].path);
            unlink(p);
        }
        ss_manifest_free(&m);
        before = h->nver;
        rc = dev_sync(&A, h, &r);
        CHECK(rc == SS_ERR_EMPTY && h->nver == before);
        /* once another device moves the hub on, empty local loses the conflict */
        put(B.work, "slot0.dat", "B-after-wipe");
        touch_all(B.work, 1000000900);
        rc = dev_sync(&B, h, &r);
        CHECK(rc == SS_OK);
        rc = dev_sync(&A, h, &r);
        CHECK(rc == SS_OK && r.action == SS_CONFLICT && r.conflict_winner == SS_PULL);
        CHECK(has(A.work, "slot0.dat", "B-after-wipe"));
    }

    SECTION("hub older than last sync is refused");
    h->nver--;
    rc = dev_sync(&A, h, &r);
    CHECK(rc == SS_ERR_ROLLBACK);
    h->nver++;

    SECTION("backup retention keeps only the newest N");
    dev_init(&F, "dev-f", SS_POLICY_HUB_WINS);
    dev_init(&G, "dev-g", SS_POLICY_HUB_WINS);
    G.cfg.keep_backups = 2;
    rc = dev_sync(&G, h, &r);                      /* empty local: no backup */
    CHECK(rc == SS_OK && !r.backed_up);
    {
        int i;
        for (i = 0; i < 3; i++) {
            char c[32];
            snprintf(c, sizeof c, "F-round-%d", i);
            rc = dev_sync(&F, h, &r);
            CHECK(rc == SS_OK);
            put(F.work, "slot0.dat", c);
            touch_all(F.work, 1000001000 + i);
            rc = dev_sync(&F, h, &r);
            CHECK(rc == SS_OK && r.action == SS_PUSH);
            rc = dev_sync(&G, h, &r);
            CHECK(rc == SS_OK && r.action == SS_PULL && r.backed_up);
        }
    }
    snprintf(p, sizeof p, "%s/backups", G.state);
    CHECK(count_entries(p) == 2);
    snprintf(p, sizeof p, "%s/backups/b1", G.state);
    CHECK(!ss_file_exists(p));
    snprintf(p, sizeof p, "%s/backups/b3", G.state);
    CHECK(ss_file_exists(p));

    SECTION("bad arguments");
    CHECK(ss_sync_title(NULL, &A.cfg, "k", A.work, A.state, &r) == SS_ERR_ARG);
    {
        ss_transport t = mock_transport(h);
        CHECK(ss_sync_title(&t, &A.cfg, "../evil", A.work, A.state, &r) == SS_ERR_ARG);
        CHECK(ss_sync_title(&t, &A.cfg, "a/b", A.work, A.state, &r) == SS_ERR_ARG);
    }

    {
        uint32_t v;
        for (v = 1; v <= h->nver; v++) ss_manifest_free(&h->hist[v]);
    }
    free(h);
}


/* ---- conflict callback, after_pull hook, device-style paths ------------ */
typedef struct { int conflict_calls, hook_calls, hook_fail; ss_action answer;
                 size_t seen_local_n, seen_hub_n; char hook_saw[64]; } cbctx;

static ss_action cb_conflict(void *u, const char *key, ss_manifest *l, ss_manifest *h) {
    cbctx *c = (cbctx *)u;
    (void)key;
    c->conflict_calls++;
    c->seen_local_n = l->n;
    c->seen_hub_n = h->n;
    return c->answer;
}
static int cb_after_pull(void *u, const char *work) {
    cbctx *c = (cbctx *)u;
    char p[600], *buf = NULL;
    c->hook_calls++;
    snprintf(p, sizeof p, "%s/slot0.dat", work);
    c->hook_saw[0] = 0;
    if (ss_read_file(p, &buf, NULL) == SS_OK) {
        snprintf(c->hook_saw, sizeof c->hook_saw, "%s", buf);
        free(buf);
    }
    return c->hook_fail ? SS_ERR_IO : SS_OK;
}

static void test_callbacks_and_paths(void) {
    mock_hub *h = (mock_hub *)calloc(1, sizeof *h);
    device A, B, C;
    cbctx cb;
    ss_result r;
    char p[600], saved[600];
    int rc;

    SECTION("conflict callback: skip, then keep local");
    snprintf(h->blobdir, sizeof h->blobdir, "%s/hub2-blobs", g_root);
    ss_mkdirs(h->blobdir);
    h->now = 1000000000;
    memset(&cb, 0, sizeof cb);
    dev_init(&A, "cb-a", SS_POLICY_HUB_WINS);
    dev_init(&B, "cb-b", SS_POLICY_HUB_WINS);
    dev_init(&C, "cb-c", SS_POLICY_HUB_WINS);
    B.cfg.user = &cb; B.cfg.on_conflict = cb_conflict;
    C.cfg.user = &cb; C.cfg.after_pull = cb_after_pull;
    put(A.work, "slot0.dat", "A1");
    CHECK(dev_sync(&A, h, &r) == SS_OK && h->nver == 1);
    put(B.work, "slot0.dat", "B-own");
    put(B.work, "extra.bin", "x");

    cb.answer = SS_NOTHING;
    rc = dev_sync(&B, h, &r);
    CHECK(rc == SS_ERR_SKIPPED && cb.conflict_calls == 1);
    CHECK(cb.seen_local_n == 2 && cb.seen_hub_n == 1);
    CHECK(h->nver == 1 && has(B.work, "slot0.dat", "B-own"));
    snprintf(p, sizeof p, "%s/state.txt", B.state);
    CHECK(!ss_file_exists(p));

    cb.answer = SS_PUSH;
    rc = dev_sync(&B, h, &r);
    CHECK(rc == SS_OK && r.action == SS_CONFLICT && r.conflict_winner == SS_PUSH && r.version == 2);
    CHECK(cb.conflict_calls == 2 && h->nver == 2);

    SECTION("conflict callback: take hub's, and is bypassed when local is empty");
    put(A.work, "slot0.dat", "A2");
    put(B.work, "slot0.dat", "B3");
    CHECK(dev_sync(&A, h, &r) == SS_OK);          /* A pulls v2, then we edit again */
    put(A.work, "slot0.dat", "A2-edit");
    CHECK(dev_sync(&A, h, &r) == SS_OK && r.action == SS_PUSH);   /* hub v3 */
    cb.answer = SS_PULL;
    cb.conflict_calls = 0;
    rc = dev_sync(&B, h, &r);
    CHECK(rc == SS_OK && r.action == SS_CONFLICT && r.conflict_winner == SS_PULL && cb.conflict_calls == 1);
    CHECK(has(B.work, "slot0.dat", "A2-edit"));
    {   /* wipe B locally and let hub move: callback must not be consulted */
        ss_manifest m; size_t i;
        put(A.work, "slot0.dat", "A4");
        CHECK(dev_sync(&A, h, &r) == SS_OK && r.action == SS_PUSH);
        ss_scan_dir(B.work, &m);
        for (i = 0; i < m.n; i++) { snprintf(p, sizeof p, "%s/%s", B.work, m.e[i].path); unlink(p); }
        ss_manifest_free(&m);
        cb.conflict_calls = 0; cb.answer = SS_PUSH;
        rc = dev_sync(&B, h, &r);
        CHECK(rc == SS_OK && cb.conflict_calls == 0 && has(B.work, "slot0.dat", "A4"));
    }

    SECTION("failed write-back: pull stays pending, is redone, never pushed");
    cb.hook_fail = 1;
    rc = dev_sync(&C, h, &r);
    CHECK(rc == SS_ERR_IO && cb.hook_calls == 1);
    CHECK(!strcmp(cb.hook_saw, "A4"));            /* hook saw the fully applied work dir */
    snprintf(p, sizeof p, "%s/state.txt", C.state);
    snprintf(saved, sizeof saved, "%s/pending", C.state);
    CHECK(!ss_file_exists(p) && ss_file_exists(saved));
    {
        uint32_t before = h->nver;
        cb.hook_fail = 0;
        C.cfg.policy = SS_POLICY_LOCAL_WINS;       /* would push if it mistook the work dir for an edit */
        rc = dev_sync(&C, h, &r);
        CHECK(rc == SS_OK && r.action == SS_PULL && h->nver == before && cb.hook_calls == 2);
        CHECK(ss_file_exists(p) && !ss_file_exists(saved));
    }
    rc = dev_sync(&C, h, &r);
    CHECK(rc == SS_OK && r.action == SS_NOTHING && cb.hook_calls == 2);  /* no hook when nothing pulled */

    SECTION("device-style paths: trailing slashes and 'dev:/' prefixes");
    {
        ss_manifest m1, m2;
        char with_slash[600], dev[600], cwd[600];
        snprintf(with_slash, sizeof with_slash, "%s//", A.work);
        CHECK(ss_scan_dir(A.work, &m1) == SS_OK && ss_scan_dir(with_slash, &m2) == SS_OK);
        CHECK(m1.n > 0 && ss_manifest_equal(&m1, &m2));
        ss_manifest_free(&m1); ss_manifest_free(&m2);

        CHECK(getcwd(cwd, sizeof cwd) != NULL);
        CHECK(chdir(g_root) == 0);
        mkdir("fake:", 0777);                     /* behaves like a mounted device */
        CHECK(ss_mkdirs("fake:/a/b/c") == SS_OK && ss_file_exists("fake:/a/b/c"));
        CHECK(ss_mkdirs("fake:") == SS_OK);
        snprintf(dev, sizeof dev, "fake:/a");
        CHECK(ss_copy_tree(A.work, "fake:/copy/") == SS_OK);
        CHECK(has("fake:/copy", "slot0.dat", "A4"));
        CHECK(ss_scan_dir("fake:/copy/", &m1) == SS_OK && m1.n > 0);
        ss_manifest_free(&m1);
        CHECK(chdir(cwd) == 0);
    }

    {
        uint32_t v;
        for (v = 1; v <= h->nver; v++) ss_manifest_free(&h->hist[v]);
    }
    free(h);
}

int main(void) {
    char tmpl[] = "/tmp/savesync-test-XXXXXX";
    char cmd[400];
    if (!mkdtemp(tmpl)) { perror("mkdtemp"); return 2; }
    snprintf(g_root, sizeof g_root, "%s", tmpl);

    test_sha256();
    test_paths();
    test_manifest();
    test_decide();
    test_retention();
    test_devices();
    test_callbacks_and_paths();

    printf("\n%d checks, %d failed\n", g_checks, g_fail);
    snprintf(cmd, sizeof cmd, "rm -rf %s", g_root);
    if (!g_fail) { if (system(cmd)) {} }
    else printf("artifacts kept in %s\n", g_root);
    return g_fail ? 1 : 0;
}
