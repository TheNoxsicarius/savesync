/* SaveSync plugin: Hollow Knight: Silksong, Switch <-> Steam.
 *
 *   silksong to-pc     <name> <in> <out>
 *   silksong to-switch <name> <in> <out> [switch-save...]
 *
 * Switch: user*.dat is plain JSON; a restore point is {"data":"base64(json)",...}.
 * PC:     user*.dat is wrap(json); a restore point is wrap({"data":"base64(wrap(json))",...}).
 * wrap = .NET string header, base64(AES-256-ECB(PKCS7(bytes))), end byte.
 *
 * The switch-save arguments are the Switch's current saves. If <in> comes from a newer game
 * than all of them, its version stamp is lowered so the Switch will load it.
 *
 * Format and version handling ported from SilkSync by notrealryan (MIT, see THIRD_PARTY.md).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { unsigned char *p; size_t n, cap; } buf;

static void die(const char *why) { fprintf(stderr, "silksong: %s\n", why); exit(1); }

static void add(buf *b, const void *data, size_t n) {
    if (b->n + n + 1 > b->cap) {
        b->cap = (b->n + n + 1) * 2;
        if (!(b->p = realloc(b->p, b->cap))) die("out of memory");
    }
    if (n) memcpy(b->p + b->n, data, n);
    b->n += n;
    b->p[b->n] = 0;
}
static void addc(buf *b, unsigned char c) { add(b, &c, 1); }

/* ---- AES-256 ----------------------------------------------------------- */
static unsigned char sbox[256], inv[256], rk[240];

static unsigned char xt(unsigned char a) { return (unsigned char)((a << 1) ^ (a & 0x80 ? 0x1B : 0)); }
static unsigned char mul(unsigned char a, unsigned char b) {
    unsigned char r = 0;
    for (; b; b >>= 1, a = xt(a))
        if (b & 1) r ^= a;
    return r;
}
static unsigned char rotl(unsigned char x, int s) { return (unsigned char)((x << s) | (x >> (8 - s))); }

static void aes_init(const char *key) {
    unsigned char p = 1, q = 1, rcon = 1, t[4];
    int i, j;
    do { /* p runs through GF(2^8), q is its inverse */
        p = (unsigned char)(p ^ xt(p));
        q ^= (unsigned char)(q << 1);
        q ^= (unsigned char)(q << 2);
        q ^= (unsigned char)(q << 4);
        if (q & 0x80) q ^= 0x09;
        sbox[p] = (unsigned char)(q ^ rotl(q, 1) ^ rotl(q, 2) ^ rotl(q, 3) ^ rotl(q, 4) ^ 0x63);
    } while (p != 1);
    sbox[0] = 0x63;
    for (i = 0; i < 256; i++) inv[sbox[i]] = (unsigned char)i;
    memcpy(rk, key, 32);
    for (i = 32; i < 240; i += 4) {
        memcpy(t, rk + i - 4, 4);
        if (i % 32 == 0) {
            unsigned char first = t[0];
            for (j = 0; j < 3; j++) t[j] = sbox[t[j + 1]];
            t[3] = sbox[first];
            t[0] ^= rcon;
            rcon = xt(rcon);
        } else if (i % 32 == 16)
            for (j = 0; j < 4; j++) t[j] = sbox[t[j]];
        for (j = 0; j < 4; j++) rk[i + j] = rk[i + j - 32] ^ t[j];
    }
}

static void add_key(unsigned char *s, int round) {
    int i;
    for (i = 0; i < 16; i++) s[i] ^= rk[round * 16 + i];
}
/* substitute bytes and rotate row r left by r (dir 1) or right (dir 3) */
static void sub_shift(unsigned char *s, const unsigned char *box, int dir) {
    unsigned char t[16];
    int r, c;
    for (c = 0; c < 4; c++)
        for (r = 0; r < 4; r++) t[c * 4 + r] = box[s[((c + r * dir) % 4) * 4 + r]];
    memcpy(s, t, 16);
}
static void mix(unsigned char *s, const unsigned char m[4]) {
    int c, r;
    for (c = 0; c < 4; c++, s += 4) {
        unsigned char a[4];
        memcpy(a, s, 4);
        for (r = 0; r < 4; r++)
            s[r] = mul(a[r], m[0]) ^ mul(a[(r + 1) % 4], m[1]) ^ mul(a[(r + 2) % 4], m[2]) ^ mul(a[(r + 3) % 4], m[3]);
    }
}
static void encrypt_block(unsigned char *s) {
    static const unsigned char m[4] = { 2, 3, 1, 1 };
    int r;
    add_key(s, 0);
    for (r = 1; r < 14; r++) { sub_shift(s, sbox, 1); mix(s, m); add_key(s, r); }
    sub_shift(s, sbox, 1);
    add_key(s, 14);
}
static void decrypt_block(unsigned char *s) {
    static const unsigned char m[4] = { 14, 11, 13, 9 };
    int r;
    add_key(s, 14);
    for (r = 13; r > 0; r--) { sub_shift(s, inv, 3); add_key(s, r); mix(s, m); }
    sub_shift(s, inv, 3);
    add_key(s, 0);
}

/* ---- base64 ------------------------------------------------------------ */
static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static void b64enc(buf *out, const unsigned char *d, size_t n) {
    size_t i;
    add(out, "", 0);
    for (i = 0; i < n; i += 3) {
        unsigned v = (unsigned)d[i] << 16 | (i + 1 < n ? d[i + 1] << 8 : 0) | (i + 2 < n ? d[i + 2] : 0);
        addc(out, B64[v >> 18]);
        addc(out, B64[v >> 12 & 63]);
        addc(out, i + 1 < n ? B64[v >> 6 & 63] : '=');
        addc(out, i + 2 < n ? B64[v & 63] : '=');
    }
}
static void b64dec(buf *out, const unsigned char *s, size_t n) {
    size_t i;
    unsigned v = 0;
    int bits = 0;
    add(out, "", 0);
    if (n % 4) die("bad base64");
    while (n && s[n - 1] == '=') n--;
    for (i = 0; i < n; i++) {
        const char *at = s[i] ? strchr(B64, s[i]) : NULL;
        if (!at) die("bad base64");
        v = (v << 6 | (unsigned)(at - B64)) & 0xFFFFFF;
        if ((bits += 6) >= 8) addc(out, (unsigned char)(v >> (bits -= 8)));
    }
}

/* ---- the PC wrapper ---------------------------------------------------- */
static const unsigned char HEADER[] = { 0, 1, 0, 0, 0, 255, 255, 255, 255, 1, 0, 0, 0, 0, 0, 0, 0, 6, 1, 0, 0, 0 };

static buf wrap(const unsigned char *d, size_t n) {
    buf enc = { 0 }, text = { 0 }, out = { 0 };
    size_t i, len, pad = 16 - n % 16;
    add(&enc, d, n);
    for (i = 0; i < pad; i++) addc(&enc, (unsigned char)pad);
    for (i = 0; i < enc.n; i += 16) encrypt_block(enc.p + i);
    b64enc(&text, enc.p, enc.n);
    add(&out, HEADER, sizeof HEADER);
    for (len = text.n; len >= 0x80; len >>= 7) addc(&out, (unsigned char)(len | 0x80));
    addc(&out, (unsigned char)len);
    add(&out, text.p, text.n);
    addc(&out, 0x0B);
    free(enc.p);
    free(text.p);
    return out;
}

static buf unwrap(const unsigned char *f, size_t n) {
    buf out = { 0 };
    size_t p = sizeof HEADER, len = 0, i, pad;
    int shift = 0;
    unsigned char c;
    if (n < sizeof HEADER + 2 || memcmp(f, HEADER, sizeof HEADER)) die("not a PC save file");
    do {
        if (p >= n || shift > 28) die("bad length");
        c = f[p++];
        len |= (size_t)(c & 0x7F) << shift;
        shift += 7;
    } while (c & 0x80);
    if (len >= n - p || f[p + len] != 0x0B) die("missing end record");
    b64dec(&out, f + p, len);
    if (!out.n || out.n % 16) die("bad encrypted length");
    for (i = 0; i < out.n; i += 16) decrypt_block(out.p + i);
    pad = out.p[out.n - 1];
    if (!pad || pad > 16 || pad > out.n) die("bad padding");
    for (i = out.n - pad; i < out.n; i++)
        if (out.p[i] != pad) die("bad padding");
    out.p[out.n -= pad] = 0;
    return out;
}

/* ---- saves and restore points ------------------------------------------ */
#define RESTORE "{\"data\":\""

/* the base64 string of a restore point, or NULL for an ordinary save */
static unsigned char *restore_data(const buf *b, size_t *len) {
    unsigned char *s;
    if (b->n < sizeof RESTORE || memcmp(b->p, RESTORE, sizeof RESTORE - 1)) return NULL;
    s = b->p + sizeof RESTORE - 1;
    *len = strspn((char *)s, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/=");
    if (s[*len] != '"') die("restore point layout");
    return s;
}

/* outer restore point with its data string replaced */
static buf with_data(const buf *outer, const unsigned char *data, size_t len, const buf *repl) {
    buf out = { 0 };
    add(&out, outer->p, (size_t)(data - outer->p));
    add(&out, repl->p, repl->n);
    add(&out, data + len, outer->n - (size_t)(data + len - outer->p));
    return out;
}

static void check_json(const buf *b) {
    size_t n = b->n, o = n >= 3 && !memcmp(b->p, "\xEF\xBB\xBF", 3) ? 3 : 0;
    while (n && strchr(" \t\r\n", b->p[n - 1])) n--;
    if (n <= o || b->p[o] != '{' || b->p[n - 1] != '}' || memchr(b->p, 0, b->n) ||
        (!strstr((char *)b->p, "\"playerData\"") && !strstr((char *)b->p, "\"saveGameData\"")))
        die("not a Silksong save");
}

static buf to_pc(const buf *sw) {
    size_t len;
    unsigned char *data = restore_data(sw, &len);
    buf inner = { 0 }, enc, text = { 0 }, outer, out;
    if (!data) { check_json(sw); return wrap(sw->p, sw->n); }
    b64dec(&inner, data, len);
    check_json(&inner);
    enc = wrap(inner.p, inner.n);
    b64enc(&text, enc.p, enc.n);
    outer = with_data(sw, data, len, &text);
    out = wrap(outer.p, outer.n);
    free(inner.p); free(enc.p); free(text.p); free(outer.p);
    return out;
}

static buf to_switch(const buf *pc) {
    buf outer = unwrap(pc->p, pc->n), enc = { 0 }, inner, text = { 0 }, out;
    size_t len;
    unsigned char *data = restore_data(&outer, &len);
    if (!data) { check_json(&outer); return outer; }
    b64dec(&enc, data, len);
    inner = unwrap(enc.p, enc.n);
    check_json(&inner);
    b64enc(&text, inner.p, inner.n);
    out = with_data(&outer, data, len, &text);
    free(outer.p); free(enc.p); free(inner.p); free(text.p);
    return out;
}

/* A PC folder can also hold saves that are already in Switch form (seen with restore points).
 * They are passed on as they are, after the same checks. */
static buf already_switch(const buf *in) {
    buf inner = { 0 }, out = { 0 };
    size_t len;
    unsigned char *data = restore_data(in, &len);
    if (data) b64dec(&inner, data, len);
    check_json(data ? &inner : in);
    free(inner.p);
    add(&out, in->p, in->n);
    return out;
}

/* ---- version stamp ----------------------------------------------------- */
#define VER "\"version\":\""
#define REV "\"RevisionBreak\":"

typedef struct { char version[32]; long rev; } stamp;

static int stamp_of(const buf *b, stamp *s) {
    const char *v = strstr((char *)b->p, VER), *r = strstr((char *)b->p, REV);
    size_t n;
    if (!v || !r) return 0;
    v += sizeof VER - 1;
    r += sizeof REV - 1;
    n = strspn(v, "0123456789.");
    if (!n || n >= sizeof s->version || v[n] != '"' || !strspn(r, "0123456789")) return 0;
    memcpy(s->version, v, n);
    s->version[n] = 0;
    s->rev = strtol(r, NULL, 10);
    return 1;
}

static int newer_version(const char *a, const char *b) {
    while (*a || *b) {
        char *ea, *eb;
        long x = strtol(a, &ea, 10), y = strtol(b, &eb, 10);
        if (x != y) return x > y;
        a = *ea == '.' ? ea + 1 : ea;
        b = *eb == '.' ? eb + 1 : eb;
    }
    return 0;
}

/* lower version and RevisionBreak values to at most `to`; every other byte stays */
static buf lower(const buf *b, const stamp *to) {
    buf out = { 0 };
    const char *s = (const char *)b->p;
    add(&out, "", 0);
    while (*s) {
        if (!strncmp(s, VER, sizeof VER - 1)) {
            char have[32];
            size_t n = strspn(s + sizeof VER - 1, "0123456789.");
            add(&out, s, sizeof VER - 1);
            s += sizeof VER - 1;
            if (n && n < sizeof have && s[n] == '"') {
                memcpy(have, s, n);
                have[n] = 0;
                if (newer_version(have, to->version)) { add(&out, to->version, strlen(to->version)); s += n; }
            }
        } else if (!strncmp(s, REV, sizeof REV - 1)) {
            size_t n;
            add(&out, s, sizeof REV - 1);
            s += sizeof REV - 1;
            n = strspn(s, "0123456789");
            if (n && strtol(s, NULL, 10) > to->rev) {
                char num[24];
                add(&out, num, (size_t)snprintf(num, sizeof num, "%ld", to->rev));
                s += n;
            }
        } else
            addc(&out, (unsigned char)*s++);
    }
    return out;
}

static buf apply_stamp(const buf *file, const stamp *to) {
    buf low = lower(file, to), inner = { 0 }, fixed, text = { 0 }, out;
    size_t len;
    unsigned char *data = restore_data(&low, &len);
    if (!data) return low;
    b64dec(&inner, data, len);
    fixed = lower(&inner, to);
    b64enc(&text, fixed.p, fixed.n);
    out = with_data(&low, data, len, &text);
    free(low.p); free(inner.p); free(fixed.p); free(text.p);
    return out;
}

/* ------------------------------------------------------------------------ */
static buf slurp(const char *path) {
    buf b = { 0 };
    char chunk[65536];
    size_t n;
    FILE *f = fopen(path, "rb");
    if (!f) die("cannot read the input");
    add(&b, "", 0);
    while ((n = fread(chunk, 1, sizeof chunk, f))) add(&b, chunk, n);
    if (ferror(f)) die("cannot read the input");
    fclose(f);
    return b;
}

int main(int argc, char **argv) {
    buf in, out, back;
    int pc, plain, i;
    FILE *f;
    if (argc < 5 || (strcmp(argv[1], "to-pc") && strcmp(argv[1], "to-switch"))) {
        fprintf(stderr, "usage: silksong to-pc|to-switch <name> <in> <out> [switch-save...]\n");
        return 2;
    }
    pc = !strcmp(argv[1], "to-pc");
    aes_init("UKu52ePUBwetZ9wNX88o54dnfKRu0T1l"); /* the game's fixed save key */
    in = slurp(argv[3]);
    plain = !pc && in.n && in.p[0] == '{';
    out = pc ? to_pc(&in) : plain ? already_switch(&in) : to_switch(&in);

    if (!plain) { /* a conversion must be reversible, or write nothing */
        back = pc ? to_switch(&out) : to_pc(&out);
        if (back.n != in.n || memcmp(back.p, in.p, in.n)) die("conversion check failed");
    }

    if (!pc) {
        stamp mine, best = { "", -1 }, s;
        for (i = 5; i < argc; i++) {
            buf ref = slurp(argv[i]);
            if (stamp_of(&ref, &s) && (s.rev > best.rev || (s.rev == best.rev && newer_version(s.version, best.version))))
                best = s;
            free(ref.p);
        }
        if (best.rev >= 0) { /* a restore point carries its save again, as base64 */
            size_t len;
            unsigned char *data = restore_data(&out, &len);
            buf inner = { 0 };
            if (data) b64dec(&inner, data, len);
            if (stamp_of(data ? &inner : &out, &mine) && mine.rev > best.rev) out = apply_stamp(&out, &best);
        }
    }
    if (!(f = fopen(argv[4], "wb")) || fwrite(out.p, 1, out.n, f) != out.n || fclose(f)) die("cannot write the output");
    return 0;
}
