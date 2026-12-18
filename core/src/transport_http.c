/*
 * Minimal HTTP/1.1 client (Connection: close, plain TCP) implementing
 * ss_transport against the hub. Works on Linux and on libnx/libounce via
 * BSD sockets. No TLS: run the hub on a LAN/VPN, or put a TLS reverse proxy
 * in front and swap this file for a libcurl transport later.
 */
#include "savesync.h"

#include <errno.h>
#include <inttypes.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

#define MAX_MEM_BODY (8u * 1024u * 1024u)
#define HDR_MAX 8192

static int dial(const ss_http_cfg *c) {
    struct addrinfo hints, *res, *p;
    int fd = -1;
    memset(&hints, 0, sizeof hints);
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_family = AF_UNSPEC;
    if (getaddrinfo(c->host, c->port, &hints, &res) != 0) return -1;
    for (p = res; p; p = p->ai_next) {
        struct timeval tv;
        fd = socket(p->ai_family, p->ai_socktype, p->ai_protocol);
        if (fd < 0) continue;
        tv.tv_sec = 30;
        tv.tv_usec = 0;
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
        if (connect(fd, p->ai_addr, p->ai_addrlen) == 0) break;
        close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    return fd;
}

static int send_all(int fd, const void *buf, size_t len) {
    const char *p = (const char *)buf;
    while (len > 0) {
        ssize_t n = send(fd, p, len, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            return SS_ERR_NET;
        }
        p += n;
        len -= (size_t)n;
    }
    return SS_OK;
}

typedef struct {
    int status;
    char *body;      /* malloc'd, NUL-terminated (memory mode) */
    size_t body_len;
} http_resp;

/*
 * Performs one request. Request body comes from `body` (memory) or
 * `body_file` (streamed, `body_len` bytes). On a 200 response the body is
 * streamed to `out_file` if given, otherwise buffered in resp->body.
 */
static int http_do(const ss_http_cfg *c, const char *method, const char *path,
                   const void *body, FILE *body_file, uint64_t body_len,
                   FILE *out_file, http_resp *resp) {
    char hdr[HDR_MAX], req[1024];
    size_t hlen = 0, i;
    int fd, rc = SS_OK, n;
    long long content_length = -1;
    char *hend = NULL;
    int to_file;

    memset(resp, 0, sizeof *resp);
    fd = dial(c);
    if (fd < 0) return SS_ERR_NET;

    n = snprintf(req, sizeof req, "%s %s HTTP/1.1\r\nHost: %s:%s\r\n", method,
                 path, c->host, c->port);
    if (c->token[0])
        n += snprintf(req + n, sizeof req - (size_t)n,
                      "Authorization: Bearer %s\r\n", c->token);
    if (body || body_file)
        n += snprintf(req + n, sizeof req - (size_t)n,
                      "Content-Length: %" PRIu64 "\r\n", body_len);
    n += snprintf(req + n, sizeof req - (size_t)n, "Connection: close\r\n\r\n");
    if (n <= 0 || (size_t)n >= sizeof req) { close(fd); return SS_ERR_ARG; }
    if ((rc = send_all(fd, req, (size_t)n)) != SS_OK) goto fail;

    if (body && body_len && (rc = send_all(fd, body, (size_t)body_len)) != SS_OK)
        goto fail;
    if (body_file) {
        static char chunk[16384];
        uint64_t left = body_len;
        while (left > 0) {
            size_t want = left < sizeof chunk ? (size_t)left : sizeof chunk;
            size_t got = fread(chunk, 1, want, body_file);
            if (got == 0) { rc = SS_ERR_IO; goto fail; }
            if ((rc = send_all(fd, chunk, got)) != SS_OK) goto fail;
            left -= got;
        }
    }

    /* read headers */
    while (!hend) {
        ssize_t r;
        if (hlen >= sizeof hdr - 1) { rc = SS_ERR_PROTO; goto fail; }
        r = recv(fd, hdr + hlen, sizeof hdr - 1 - hlen, 0);
        if (r <= 0) { rc = SS_ERR_NET; goto fail; }
        hlen += (size_t)r;
        hdr[hlen] = 0;
        hend = strstr(hdr, "\r\n\r\n");
    }
    if (sscanf(hdr, "HTTP/%*d.%*d %d", &resp->status) != 1) {
        rc = SS_ERR_PROTO;
        goto fail;
    }
    for (i = 0; i < (size_t)(hend - hdr); i++) {
        if ((i == 0 || hdr[i - 1] == '\n') &&
            strncasecmp(hdr + i, "Content-Length:", 15) == 0) {
            content_length = atoll(hdr + i + 15);
            break;
        }
    }
    to_file = (out_file != NULL && resp->status == 200);

    {
        size_t have = hlen - (size_t)(hend + 4 - hdr);
        const char *first = hend + 4;
        size_t cap = 0;
        uint64_t total = 0;
        char buf[8192];

        if (!to_file) {
            cap = content_length >= 0 ? (size_t)content_length + 1 : 4096;
            if (content_length > (long long)MAX_MEM_BODY) { rc = SS_ERR_PROTO; goto fail; }
            resp->body = (char *)malloc(cap);
            if (!resp->body) { rc = SS_ERR_NOMEM; goto fail; }
        }
        for (;;) {
            const char *src;
            size_t len;
            if (have) { src = first; len = have; have = 0; }
            else {
                ssize_t r;
                if (content_length >= 0 && total >= (uint64_t)content_length) break;
                r = recv(fd, buf, sizeof buf, 0);
                if (r < 0) { rc = SS_ERR_NET; goto fail; }
                if (r == 0) break;
                src = buf;
                len = (size_t)r;
            }
            if (content_length >= 0 && total + len > (uint64_t)content_length)
                len = (size_t)((uint64_t)content_length - total);
            if (to_file) {
                if (len && fwrite(src, 1, len, out_file) != len) { rc = SS_ERR_IO; goto fail; }
            } else {
                if (resp->body_len + len + 1 > cap) {
                    char *nb;
                    cap = (resp->body_len + len + 1) * 2;
                    if (cap > MAX_MEM_BODY + 2) { rc = SS_ERR_PROTO; goto fail; }
                    nb = (char *)realloc(resp->body, cap);
                    if (!nb) { rc = SS_ERR_NOMEM; goto fail; }
                    resp->body = nb;
                }
                memcpy(resp->body + resp->body_len, src, len);
                resp->body_len += len;
            }
            total += len;
        }
        if (content_length >= 0 && total < (uint64_t)content_length) {
            rc = SS_ERR_NET; /* connection dropped mid-body */
            goto fail;
        }
        if (resp->body) resp->body[resp->body_len] = 0;
    }
    close(fd);
    return SS_OK;
fail:
    close(fd);
    free(resp->body);
    resp->body = NULL;
    return rc;
}

/* 401 means the token is wrong: say so instead of a vague protocol error */
static int bad_status(int status, int otherwise) { return status == 401 ? SS_ERR_AUTH : otherwise; }

/* ---- transport callbacks ---------------------------------------------- */
static int t_get_manifest(void *u, const char *key, ss_manifest *out) {
    ss_http_cfg *c = (ss_http_cfg *)u;
    char path[300];
    http_resp r;
    int rc;
    snprintf(path, sizeof path, "/v1/titles/%s/manifest", key);
    if ((rc = http_do(c, "GET", path, NULL, NULL, 0, NULL, &r)) != SS_OK) return rc;
    if (r.status != 200) rc = bad_status(r.status, SS_ERR_PROTO);
    else rc = ss_manifest_parse(r.body, r.body_len, out);
    free(r.body);
    return rc;
}

static int t_commit(void *u, const char *key, ss_manifest *m, uint32_t base,
                    const char *device, uint32_t *new_version, ss_manifest *out) {
    ss_http_cfg *c = (ss_http_cfg *)u;
    char path[300], extra[48], *text;
    size_t tlen;
    http_resp r;
    int rc;

    snprintf(path, sizeof path, "/v1/titles/%s/commit", key);
    snprintf(extra, sizeof extra, "base %u\n", (unsigned)base);
    strncpy(m->device, device, sizeof m->device - 1);
    m->device[sizeof m->device - 1] = 0;
    text = ss_manifest_serialize(m, extra, &tlen);
    if (!text) return SS_ERR_NOMEM;
    rc = http_do(c, "POST", path, text, NULL, tlen, NULL, &r);
    free(text);
    if (rc != SS_OK) return rc;

    if (r.status == 200) {
        unsigned v = 0;
        if (sscanf(r.body, "version %u", &v) == 1 && v > 0) {
            *new_version = v;
            rc = SS_OK;
        } else rc = SS_ERR_PROTO;
    } else if (r.status == 409) {
        rc = ss_manifest_parse(r.body, r.body_len, out);
        if (rc == SS_OK) rc = SS_E_CONFLICT;
    } else if (r.status == 422) {
        rc = ss_hashlist_parse(r.body, r.body_len, out);
        if (rc == SS_OK) rc = SS_E_MISSING;
    } else rc = bad_status(r.status, SS_ERR_PROTO);
    free(r.body);
    return rc;
}

static int t_put_blob(void *u, const char *hash, const char *src, uint64_t size) {
    ss_http_cfg *c = (ss_http_cfg *)u;
    char path[128];
    FILE *f = fopen(src, "rb");
    http_resp r;
    int rc;
    if (!f) return SS_ERR_IO;
    snprintf(path, sizeof path, "/v1/blobs/%s", hash);
    rc = http_do(c, "PUT", path, NULL, f, size, NULL, &r);
    fclose(f);
    if (rc != SS_OK) return rc;
    rc = (r.status == 200 || r.status == 201) ? SS_OK : bad_status(r.status, SS_ERR_NET);
    free(r.body);
    return rc;
}

static int t_get_blob(void *u, const char *hash, const char *dst) {
    ss_http_cfg *c = (ss_http_cfg *)u;
    char path[128];
    FILE *f = fopen(dst, "wb");
    http_resp r;
    int rc;
    if (!f) return SS_ERR_IO;
    snprintf(path, sizeof path, "/v1/blobs/%s", hash);
    rc = http_do(c, "GET", path, NULL, NULL, 0, f, &r);
    if (fclose(f) != 0 && rc == SS_OK) rc = SS_ERR_IO;
    if (rc == SS_OK && r.status != 200) rc = bad_status(r.status, SS_ERR_NET);
    free(r.body);
    if (rc != SS_OK) unlink(dst);
    return rc;
}

static int t_list_titles(void *u, ss_manifest *out) {
    ss_http_cfg *c = (ss_http_cfg *)u;
    http_resp r;
    int rc;
    size_t pos = 0;
    ss_manifest_init(out);
    if ((rc = http_do(c, "GET", "/v1/titles", NULL, NULL, 0, NULL, &r)) != SS_OK) return rc;
    if (r.status != 200) { rc = bad_status(r.status, SS_ERR_PROTO); free(r.body); return rc; }
    while (pos < r.body_len) {
        const char *line = r.body + pos;
        const char *nl = (const char *)memchr(line, '\n', r.body_len - pos);
        size_t ll = nl ? (size_t)(nl - line) : r.body_len - pos;
        char key[160];
        unsigned ver = 0;
        pos += ll + (nl ? 1 : 0);
        if (ll == 0) continue;
        if (ll >= sizeof key) continue; /* not a key we could ever have synced */
        memcpy(key, line, ll);
        key[ll] = 0;
        {
            char *sp = strrchr(key, ' ');
            if (!sp || sscanf(sp + 1, "%u", &ver) != 1) continue;
            *sp = 0;
        }
        if (ss_manifest_add(out, key, ver, "") != SS_OK) { rc = SS_ERR_NOMEM; break; }
    }
    free(r.body);
    if (rc != SS_OK) ss_manifest_free(out);
    return rc;
}

ss_transport ss_http_transport(ss_http_cfg *cfg) {
    ss_transport t;
    t.user = cfg;
    t.get_manifest = t_get_manifest;
    t.commit = t_commit;
    t.put_blob = t_put_blob;
    t.get_blob = t_get_blob;
    t.list_titles = t_list_titles;
    return t;
}
