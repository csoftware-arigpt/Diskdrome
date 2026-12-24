/* http.c - libcurl wrapper, URL encoding, MD5
 * SPDX-License-Identifier: CC-BY-NC-SA-4.0
 */
#include "app.h"
#include "crypto.h"
#include "curl_min.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>

static int curl_inited = 0;
static void ensure_curl(void) {
    if (!curl_inited) { curl_global_init(CURL_GLOBAL_DEFAULT); curl_inited = 1; }
}

static size_t buf_write_cb(char *ptr, size_t size, size_t nmemb, void *ud) {
    Buf *b = (Buf *)ud;
    size_t n = size * nmemb;
    if (buf_append(b, ptr, n) != 0) return 0;
    return n;
}

typedef int (*CurlProgressFn)(void *, long long, long long, long long, long long);

static int progress_bridge(void *ud, long long dltotal, long long dlnow, long long ultotal, long long ulnow) {
    struct { HttpProgress fn; void *ud; } *p = ud;
    if (!p || !p->fn) return 0;
    return p->fn(p->ud, dltotal, dlnow, ultotal, ulnow);
}

static void setup_common(CURL *c, const char *url, int timeout_s, int connect_s) {
    if (timeout_s < 1) timeout_s = 1;
    if (connect_s < 1) connect_s = 1;
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, (long)timeout_s);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, (long)connect_s);
    curl_easy_setopt(c, CURLOPT_USERAGENT, "Diskdrome/1.0");
    curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 2L);
    curl_easy_setopt(c, CURLOPT_CAINFO, "/etc/ssl/certs/ca-certificates.crt");
    curl_easy_setopt(c, CURLOPT_CAPATH, "/etc/ssl/certs");
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, 30L);
}

int http_get(const char *url, Buf *out, int timeout_s, int connect_s, HttpProgress prog, void *ud, int *http_code) {
    ensure_curl();
    if (http_code) *http_code = 0;
    CURL *c = curl_easy_init();
    if (!c) return -1;
    struct { HttpProgress fn; void *ud; } pdata = { prog, ud };
    setup_common(c, url, timeout_s, connect_s);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, (void *)buf_write_cb);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, out);
    if (prog) {
        curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(c, CURLOPT_PROGRESSFUNCTION, (void *)progress_bridge);
        curl_easy_setopt(c, CURLOPT_PROGRESSDATA, &pdata);
    } else {
        curl_easy_setopt(c, CURLOPT_NOPROGRESS, 1L);
    }
    CURLcode rc = curl_easy_perform(c);
    long code = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
    curl_easy_cleanup(c);
    if (http_code) *http_code = (int)code;
    if (rc != CURLE_OK) {
        fprintf(stderr, "http_get: %s -> %s\n", url, curl_easy_strerror(rc));
        return -1;
    }
    if (code != 200) return -1;
    return 0;
}

typedef struct {
    HttpChunkFn fn;
    void *ud;
    int stopped;
    int bad;
} StreamState;

static size_t stream_write_cb(char *ptr, size_t size, size_t nmemb, void *ud) {
    StreamState *s = (StreamState *)ud;
    size_t n = size * nmemb;
    int r = s->fn(s->ud, ptr, n);
    if (r == 0) return n;
    if (r > 0) { s->stopped = 1; return 0; } /* abort transfer, caller got what it needed */
    s->bad = 1;
    return 0;
}

int http_get_stream(const char *url, int timeout_s, int connect_timeout_s, HttpChunkFn fn, void *ud, int *http_code) {
    ensure_curl();
    if (http_code) *http_code = 0;
    CURL *c = curl_easy_init();
    if (!c) return -1;
    StreamState s;
    memset(&s, 0, sizeof s);
    s.fn = fn; s.ud = ud;
    setup_common(c, url, timeout_s, connect_timeout_s);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, (void *)stream_write_cb);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &s);
    curl_easy_setopt(c, CURLOPT_NOPROGRESS, 1L);
    CURLcode rc = curl_easy_perform(c);
    long code = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
    curl_easy_cleanup(c);
    if (http_code) *http_code = (int)code;
    if (code != 200) return -1;
    if (s.bad) return -1;
    if (s.stopped) return 0;
    return rc == CURLE_OK ? 0 : -1;
}

typedef struct {
    FILE *f;
    long long got, total;
    HttpProgress prog;
    void *ud;
} DlState;

static size_t dl_write_cb(char *ptr, size_t size, size_t nmemb, void *ud) {
    DlState *d = (DlState *)ud;
    size_t n = size * nmemb;
    if (fwrite(ptr, 1, n, d->f) != n) return 0;
    d->got += (long long)n;
    return n;
}

static int dl_progress_bridge(void *ud, long long dltotal, long long dlnow, long long ultotal, long long ulnow) {
    DlState *d = (DlState *)ud;
    if (dltotal > 0) d->total = dltotal;
    if (d->prog) return d->prog(d->ud, dltotal, dlnow, ultotal, ulnow);
    return 0;
}

int http_download(const char *url, const char *path, int timeout_s, HttpProgress prog, void *ud,
                  long long *got, long long *total, int *http_code) {
    ensure_curl();
    if (http_code) *http_code = 0;
    if (got) *got = 0;
    if (total) *total = 0;
    char part[600];
    snprintf(part, sizeof part, "%s.part", path);
    DlState d;
    memset(&d, 0, sizeof d);
    d.f = fopen(part, "wb");
    if (!d.f) return -1;
    d.prog = prog; d.ud = ud;
    CURL *c = curl_easy_init();
    if (!c) { fclose(d.f); unlink(part); return -1; }
    setup_common(c, url, timeout_s, 10);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, (void *)dl_write_cb);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &d);
    curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(c, CURLOPT_PROGRESSFUNCTION, (void *)dl_progress_bridge);
    curl_easy_setopt(c, CURLOPT_PROGRESSDATA, &d);
    CURLcode rc = curl_easy_perform(c);
    long code = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
    curl_easy_cleanup(c);
    if (http_code) *http_code = (int)code;
    if (got) *got = d.got;
    if (total) *total = d.total;
    int ok = (rc == CURLE_OK && code == 200 && d.got > 0);
    if (ok) { fflush(d.f); fsync(fileno(d.f)); }
    fclose(d.f);
    if (!ok) {
        fprintf(stderr, "http_download: %s -> rc=%d http=%ld got=%lld\n", url, (int)rc, code, d.got);
        unlink(part);
        return -1;
    }
    if (rename(part, path) != 0) { unlink(part); return -1; }
    return 0;
}

void url_encode(const char *in, char *out, size_t outn) {
    static const char hex[] = "0123456789ABCDEF";
    size_t o = 0;
    if (!out || !outn) return;
    if (!in) { out[0] = 0; return; }
    for (const unsigned char *p = (const unsigned char *)in; *p && o + 4 < outn; p++) {
        unsigned char c = *p;
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') out[o++] = (char)c;
        else {
            out[o++] = '%';
            out[o++] = hex[c >> 4];
            out[o++] = hex[c & 15];
        }
    }
    out[o] = 0;
}

void md5_hex(const char *s, char *out33) {
    unsigned char d[16];
    MD5((const unsigned char *)(s ? s : ""), strlen(s ? s : ""), d);
    static const char hex[] = "0123456789abcdef";
    for (int i = 0; i < 16; i++) {
        out33[i * 2] = hex[d[i] >> 4];
        out33[i * 2 + 1] = hex[d[i] & 15];
    }
    out33[32] = 0;
}
