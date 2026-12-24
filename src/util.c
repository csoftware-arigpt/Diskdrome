/* util.c - small helpers
 * SPDX-License-Identifier: CC-BY-NC-SA-4.0
 */
#include "app.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>

long long now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

long long now_unix_ms(void) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (long long)tv.tv_sec * 1000 + tv.tv_usec / 1000;
}

void sleep_ms(int ms) {
    if (ms > 0) usleep((useconds_t)ms * 1000);
}

void copy_str(char *dst, size_t n, const char *src) {
    if (!dst || !n) return;
    if (!src) { dst[0] = 0; return; }
    snprintf(dst, n, "%s", src);
}

int ends_with_ci(const char *s, const char *suf) {
    if (!s || !suf) return 0;
    size_t ls = strlen(s), lf = strlen(suf);
    return ls >= lf && strcasecmp(s + ls - lf, suf) == 0;
}

int parse_int(const char *s, int def) {
    if (!s) return def;
    while (*s == ' ' || *s == '\t') s++;
    if (!*s) return def;
    char *end = NULL;
    long v = strtol(s, &end, 10);
    if (end == s) return def;
    return (int)v;
}

int utf8_len(const char *s) {
    int n = 0;
    if (!s) return 0;
    while (*s) { if (((unsigned char)*s & 0xC0) != 0x80) n++; s++; }
    return n;
}

void utf8_trunc(char *s, size_t maxbytes) {
    if (!s) return;
    size_t l = strlen(s);
    if (l <= maxbytes) return;
    if (maxbytes == 0) { s[0] = 0; return; }
    l = maxbytes;
    while (l > 0 && ((unsigned char)s[l] & 0xC0) == 0x80) l--;
    s[l] = 0;
}

void sanitize_fname(const char *in, char *out, size_t outn) {
    if (!out || !outn) return;
    if (!in) { out[0] = 0; return; }
    size_t j = 0;
    for (const unsigned char *p = (const unsigned char *)in; *p && j + 1 < outn; p++) {
        unsigned char c = *p;
        if (c < 0x20 || c == 0x7f) continue;
        if (strchr("/\\:*?\"<>|", c)) c = '_';
        if (c == ' ' && (j == 0 || out[j - 1] == ' ')) continue;
        out[j++] = (char)c;
    }
    while (j > 0 && (out[j - 1] == ' ' || out[j - 1] == '.')) j--;
    out[j] = 0;
    if (!out[0]) snprintf(out, outn, "unknown");
    if (j > 90) {
        j = 90;
        while (j > 0 && ((unsigned char)out[j] & 0xC0) == 0x80) j--;
        out[j] = 0;
    }
}

int mkdir_p(const char *path) {
    char tmp[512];
    copy_str(tmp, sizeof tmp, path);
    size_t len = strlen(tmp);
    while (len > 1 && tmp[len - 1] == '/') tmp[--len] = 0;
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = 0;
            if (mkdir(tmp, 0777) != 0 && errno != EEXIST) return -1;
            *p = '/';
        }
    }
    if (mkdir(tmp, 0777) != 0 && errno != EEXIST) return -1;
    return 0;
}

int file_exists(const char *path) {
    struct stat st;
    return path && stat(path, &st) == 0;
}

long file_size(const char *path) {
    struct stat st;
    if (!path || stat(path, &st) != 0) return -1;
    return (long)st.st_size;
}

char *read_file(const char *path, size_t *len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 0 || sz > 32 * 1024 * 1024) { fclose(f); return NULL; }
    char *buf = malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t rd = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    buf[rd] = 0;
    if (len) *len = rd;
    return buf;
}

int write_file_atomic(const char *path, const void *data, size_t len) {
    char tmp[600];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -1;
    const char *p = data;
    size_t left = len;
    while (left > 0) {
        ssize_t w = write(fd, p, left);
        if (w <= 0) { if (errno == EINTR) continue; close(fd); unlink(tmp); return -1; }
        p += w; left -= (size_t)w;
    }
    fsync(fd);
    close(fd);
    if (rename(tmp, path) != 0) { unlink(tmp); return -1; }
    return 0;
}

void fmt_time_ms(int ms, char *out, size_t n) {
    if (ms < 0) ms = 0;
    int s = ms / 1000;
    int h = s / 3600, m = (s / 60) % 60, sec = s % 60;
    if (h > 0) snprintf(out, n, "%d:%02d:%02d", h, m, sec);
    else snprintf(out, n, "%d:%02d", m, sec);
}

uint32_t color_mix(uint32_t a, uint32_t b, int t) {
    if (t < 0) t = 0;
    if (t > 256) t = 256;
    int ar = (a >> 16) & 255, ag = (a >> 8) & 255, ab = a & 255;
    int br = (b >> 16) & 255, bg = (b >> 8) & 255, bb = b & 255;
    int r = (ar * (256 - t) + br * t) >> 8;
    int g = (ag * (256 - t) + bg * t) >> 8;
    int bl = (ab * (256 - t) + bb * t) >> 8;
    return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)bl;
}

uint32_t color_alpha(uint32_t fg, uint32_t bg, int a) {
    if (a < 0) a = 0;
    if (a > 255) a = 255;
    int fr = (fg >> 16) & 255, fg2 = (fg >> 8) & 255, fb = fg & 255;
    int br = (bg >> 16) & 255, bg2 = (bg >> 8) & 255, bb = bg & 255;
    int r = (fr * a + br * (255 - a)) / 255;
    int g = (fg2 * a + bg2 * (255 - a)) / 255;
    int b = (fb * a + bb * (255 - a)) / 255;
    return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

/* ---- growable byte buffer (used by player.c and http.c) ---- */
void buf_init(Buf *b, int max) {
    b->data = NULL; b->len = 0; b->cap = 0; b->max = max > 0 ? max : 8 * 1024 * 1024;
}
void buf_free(Buf *b) {
    free(b->data); b->data = NULL; b->len = b->cap = 0;
}
int buf_append(Buf *b, const void *data, size_t len) {
    if (!b || !data) return -1;
    if (b->len + len + 1 > (size_t)b->max) return -1;
    if (b->len + len + 1 > b->cap) {
        size_t nc = b->cap ? b->cap * 2 : 4096;
        while (nc < b->len + len + 1) nc *= 2;
        if (nc > (size_t)b->max + 1) nc = (size_t)b->max + 1;
        char *nd = realloc(b->data, nc);
        if (!nd) return -1;
        b->data = nd; b->cap = nc;
    }
    memcpy(b->data + b->len, data, len);
    b->len += len;
    b->data[b->len] = 0;
    return 0;
}
