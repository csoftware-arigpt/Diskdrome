/* gfx.c - framebuffer, 2D drawing, TrueType text, cover images
 * SPDX-License-Identifier: CC-BY-NC-SA-4.0
 */
#include "app.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <time.h>
#include <sys/mman.h>
#include <sys/ioctl.h>
#include <linux/fb.h>

#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#include "stb_image.h"

#ifndef FBIO_WAITFORVSYNC
#define FBIO_WAITFORVSYNC _IOW('F', 0x20, __u32)
#endif

static uint32_t lcd[SCREEN_W * SCREEN_H];
static int clip_x0 = 0, clip_y0 = 0, clip_x1 = SCREEN_W, clip_y1 = SCREEN_H;

void gfx_clip(int x, int y, int w, int h) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > SCREEN_W) w = SCREEN_W - x;
    if (y + h > SCREEN_H) h = SCREEN_H - y;
    clip_x0 = x; clip_y0 = y;
    clip_x1 = x + (w > 0 ? w : 0);
    clip_y1 = y + (h > 0 ? h : 0);
}

void gfx_clip_reset(void) {
    clip_x0 = 0; clip_y0 = 0; clip_x1 = SCREEN_W; clip_y1 = SCREEN_H;
}

/* ---------------- framebuffer ---------------- */
static int fbfd = -1;
static unsigned char *fb_mem = NULL;
static struct fb_var_screeninfo vinfo;
static struct fb_fix_screeninfo finfo;
static size_t fb_page = 0;
static int fb_render = 1, fb_disp = 0, fb_ok = 0;
static uint64_t last_flush_ms = 0;

static int fb_wait_vsync(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    uint64_t after = (uint64_t)now.tv_sec * 1000000000ULL + (uint64_t)now.tv_nsec;
    for (int i = 0; i < 64; i++) {
        uint64_t ts = 0;
        int ret;
        do { ret = ioctl(fbfd, FBIO_WAITFORVSYNC, &ts); } while (ret < 0 && errno == EINTR);
        if (ret < 0) return -1;
        if (ts <= after) continue;
        return 0;
    }
    return -1;
}

static int fb_init(void) {
    fbfd = open("/dev/fb0", O_RDWR);
    if (fbfd < 0) return -1;
    if (ioctl(fbfd, FBIOGET_FSCREENINFO, &finfo) < 0) { close(fbfd); fbfd = -1; return -1; }
    if (ioctl(fbfd, FBIOGET_VSCREENINFO, &vinfo) < 0) { close(fbfd); fbfd = -1; return -1; }
    if (vinfo.xres != SCREEN_W || vinfo.yres != SCREEN_H || vinfo.bits_per_pixel != 32 ||
        vinfo.yres_virtual < 2 * SCREEN_H) {
        fprintf(stderr, "gfx: unexpected framebuffer %ux%u %ubpp virt=%u\n",
                vinfo.xres, vinfo.yres, vinfo.bits_per_pixel, vinfo.yres_virtual);
        close(fbfd); fbfd = -1; return -1;
    }
    fb_page = (size_t)finfo.line_length * SCREEN_H;
    fb_mem = mmap(NULL, fb_page * 2, PROT_READ | PROT_WRITE, MAP_SHARED, fbfd, 0);
    if (fb_mem == MAP_FAILED) { fb_mem = NULL; close(fbfd); fbfd = -1; return -1; }
    memset(fb_mem, 0, fb_page * 2);
    fb_render = 1; fb_disp = 0;
    vinfo.yoffset = 0;
    ioctl(fbfd, FBIOPAN_DISPLAY, &vinfo);
    fb_wait_vsync();
    fb_ok = 1;
    return 0;
}

static void flush_impl(int force) {
    long long t = now_ms();
    if (!force && t - last_flush_ms < 16) return; /* ~60 fps cap */
    last_flush_ms = t;
    if (!fb_ok || !fb_mem) return;
    uint32_t *dst = (uint32_t *)(fb_mem + (size_t)fb_render * fb_page);
    int stride = (int)(finfo.line_length / 4);
    for (int y = 0; y < SCREEN_H; y++) {
        const uint32_t *src = lcd + (size_t)y * SCREEN_W;
        uint32_t *row = dst + (size_t)(SCREEN_H - 1 - y) * stride;
        for (int x = 0; x < SCREEN_W; x++) row[SCREEN_W - 1 - x] = src[x];
    }
    vinfo.yoffset = (unsigned)fb_render * SCREEN_H;
    if (ioctl(fbfd, FBIOPAN_DISPLAY, &vinfo) == 0 && fb_wait_vsync() == 0) {
        fb_disp = fb_render;
        fb_render = 1 - fb_render;
    }
}

void gfx_flush(void) { flush_impl(0); }
void gfx_flush_force(void) { flush_impl(1); }

/* ---------------- fonts ---------------- */
static unsigned char *ttf_regular = NULL, *ttf_bold = NULL;
static long ttf_regular_len = 0, ttf_bold_len = 0;
static stbtt_fontinfo f_regular, f_bold;
static int have_regular = 0, have_bold = 0;
static int asc_regular = 0, asc_bold = 0;

typedef struct {
    uint32_t key;
    uint8_t *bmp;
    short w, h, xoff, yoff, adv;
} Glyph;
#define GLYPH_CACHE 1500
static Glyph gcache[GLYPH_CACHE];
static int gcache_next = 0;

static unsigned char *load_font(const char *dir, const char *name, long *len) {
    char p[600];
    const char *cands[5];
    int n = 0;
    if (dir && *dir) { snprintf(p, sizeof p, "%s/%s", dir, name); cands[n++] = strdup(p); }
    snprintf(p, sizeof p, "./%s", name); cands[n++] = strdup(p);
    snprintf(p, sizeof p, "third_party/fonts/%s", name); cands[n++] = strdup(p);
    snprintf(p, sizeof p, "/tmp/sdcard/apps/diskdrome/%s", name); cands[n++] = strdup(p);
    unsigned char *d = NULL;
    for (int i = 0; i < n; i++) {
        d = (unsigned char *)read_file(cands[i], (size_t *)len);
        if (d) break;
    }
    for (int i = 0; i < n; i++) free((void *)cands[i]);
    return d;
}

int gfx_init(const char *font_dir) {
    fb_init();
    ttf_regular = load_font(font_dir, "DejaVuSans.ttf", &ttf_regular_len);
    ttf_bold = load_font(font_dir, "DejaVuSans-Bold.ttf", &ttf_bold_len);
    if (ttf_regular) have_regular = stbtt_InitFont(&f_regular, ttf_regular, stbtt_GetFontOffsetForIndex(ttf_regular, 0));
    if (ttf_bold) have_bold = stbtt_InitFont(&f_bold, ttf_bold, stbtt_GetFontOffsetForIndex(ttf_bold, 0));
    if (have_regular) {
        int asc, desc, gap;
        stbtt_GetFontVMetrics(&f_regular, &asc, &desc, &gap);
        float sc = stbtt_ScaleForPixelHeight(&f_regular, 16);
        asc_regular = (int)floorf(asc * sc);
    }
    if (have_bold) {
        int asc, desc, gap;
        stbtt_GetFontVMetrics(&f_bold, &asc, &desc, &gap);
        float sc = stbtt_ScaleForPixelHeight(&f_bold, 16);
        asc_bold = (int)floorf(asc * sc);
    }
    return (fb_ok || 1) ? 0 : -1;
}

void gfx_shutdown(void) {
    if (fb_mem) munmap(fb_mem, fb_page * 2);
    if (fbfd >= 0) close(fbfd);
    fb_mem = NULL; fbfd = -1; fb_ok = 0;
}

/* ---------------- pixels ---------------- */
static inline int in_clip(int x, int y) {
    return x >= clip_x0 && x < clip_x1 && y >= clip_y0 && y < clip_y1 &&
           (unsigned)x < SCREEN_W && (unsigned)y < SCREEN_H;
}
static inline void px(int x, int y, uint32_t c) {
    if (in_clip(x, y)) lcd[y * SCREEN_W + x] = c;
}
static inline void pxa(int x, int y, uint32_t c, int a) {
    if (!in_clip(x, y) || a <= 0) return;
    uint32_t *p = &lcd[y * SCREEN_W + x];
    if (a >= 255) { *p = c; return; }
    *p = color_alpha(c, *p, a);
}

void gfx_clear(uint32_t c) {
    gfx_clip_reset();
    for (int i = 0; i < SCREEN_W * SCREEN_H; i++) lcd[i] = c;
}

static void clamp_rect(int *x, int *y, int *w, int *h) {
    int x0 = *x < clip_x0 ? clip_x0 : *x, y0 = *y < clip_y0 ? clip_y0 : *y;
    int x1 = *x + *w > clip_x1 ? clip_x1 : *x + *w;
    int y1 = *y + *h > clip_y1 ? clip_y1 : *y + *h;
    if (x1 < x0) x1 = x0;
    if (y1 < y0) y1 = y0;
    *x = x0; *y = y0; *w = x1 - x0; *h = y1 - y0;
}

void gfx_fill(int x, int y, int w, int h, uint32_t c) {
    if (w <= 0 || h <= 0) return;
    clamp_rect(&x, &y, &w, &h);
    for (int yy = y; yy < y + h; yy++)
        for (int xx = x; xx < x + w; xx++) lcd[yy * SCREEN_W + xx] = c;
}

void gfx_fill_a(int x, int y, int w, int h, uint32_t c, int alpha) {
    if (w <= 0 || h <= 0 || alpha <= 0) return;
    clamp_rect(&x, &y, &w, &h);
    for (int yy = y; yy < y + h; yy++)
        for (int xx = x; xx < x + w; xx++) pxa(xx, yy, c, alpha);
}

/* signed distance to rounded rectangle (negative inside) */
static float rrect_dist(float px_, float py_, float x, float y, float w, float h, float r) {
    float hw = w * 0.5f, hh = h * 0.5f;
    if (r > hw) r = hw;
    if (r > hh) r = hh;
    float qx = fabsf(px_ - (x + hw)) - (hw - r);
    float qy = fabsf(py_ - (y + hh)) - (hh - r);
    float ox = qx > 0 ? qx : 0, oy = qy > 0 ? qy : 0;
    float outside = sqrtf(ox * ox + oy * oy);
    float inside = fminf(fmaxf(qx, qy), 0.0f);
    return outside + inside - r;
}

void gfx_round(int x, int y, int w, int h, int r, uint32_t c) {
    if (w <= 0 || h <= 0) return;
    if (r <= 0) { gfx_fill(x, y, w, h, c); return; }
    int rx0 = x, ry0 = y, rw = w, rh = h;
    clamp_rect(&rx0, &ry0, &rw, &rh);
    for (int yy = ry0; yy < ry0 + rh; yy++) {
        for (int xx = rx0; xx < rx0 + rw; xx++) {
            float d = rrect_dist(xx + 0.5f, yy + 0.5f, (float)x, (float)y, (float)w, (float)h, (float)r);
            float cov = 0.5f - d;
            if (cov <= 0) continue;
            if (cov >= 1) px(xx, yy, c);
            else pxa(xx, yy, c, (int)(cov * 255));
        }
    }
}

void gfx_round_a(int x, int y, int w, int h, int r, uint32_t c, int alpha) {
    if (w <= 0 || h <= 0 || alpha <= 0) return;
    if (alpha > 255) alpha = 255;
    if (r <= 0) { gfx_fill_a(x, y, w, h, c, alpha); return; }
    int rx0 = x, ry0 = y, rw = w, rh = h;
    clamp_rect(&rx0, &ry0, &rw, &rh);
    for (int yy = ry0; yy < ry0 + rh; yy++) {
        for (int xx = rx0; xx < rx0 + rw; xx++) {
            float d = rrect_dist(xx + 0.5f, yy + 0.5f, (float)x, (float)y, (float)w, (float)h, (float)r);
            float cov = 0.5f - d;
            if (cov <= 0) continue;
            int a = (int)(cov * alpha);
            if (a > 0) pxa(xx, yy, c, a);
        }
    }
}

void gfx_round_outline(int x, int y, int w, int h, int r, uint32_t c, int thick) {
    if (thick < 1) thick = 1;
    int rx0 = x, ry0 = y, rw = w, rh = h;
    clamp_rect(&rx0, &ry0, &rw, &rh);
    for (int yy = ry0; yy < ry0 + rh; yy++) {
        for (int xx = rx0; xx < rx0 + rw; xx++) {
            float d = rrect_dist(xx + 0.5f, yy + 0.5f, (float)x, (float)y, (float)w, (float)h, (float)r);
            float cov = fminf(0.5f - d, d + (float)thick + 0.5f);
            if (cov <= 0) continue;
            pxa(xx, yy, c, cov >= 1 ? 255 : (int)(cov * 255));
        }
    }
}

void gfx_circle(int cx, int cy, int r, uint32_t c) {
    int y0 = cy - r < clip_y0 ? clip_y0 : cy - r, y1 = cy + r > clip_y1 - 1 ? clip_y1 - 1 : cy + r;
    int x0 = cx - r < clip_x0 ? clip_x0 : cx - r, x1 = cx + r > clip_x1 - 1 ? clip_x1 - 1 : cx + r;
    for (int yy = y0; yy <= y1; yy++) {
        for (int xx = x0; xx <= x1; xx++) {
            float d = sqrtf((float)(xx - cx) * (xx - cx) + (float)(yy - cy) * (yy - cy));
            float cov = (float)r + 0.5f - d;
            if (cov <= 0) continue;
            if (cov >= 1) px(xx, yy, c);
            else pxa(xx, yy, c, (int)(cov * 255));
        }
    }
}

void gfx_circle_a(int cx, int cy, int r, uint32_t c, int alpha) {
    if (alpha <= 0) return;
    int y0 = cy - r < clip_y0 ? clip_y0 : cy - r, y1 = cy + r > clip_y1 - 1 ? clip_y1 - 1 : cy + r;
    int x0 = cx - r < clip_x0 ? clip_x0 : cx - r, x1 = cx + r > clip_x1 - 1 ? clip_x1 - 1 : cx + r;
    for (int yy = y0; yy <= y1; yy++) {
        for (int xx = x0; xx <= x1; xx++) {
            float d = sqrtf((float)(xx - cx) * (xx - cx) + (float)(yy - cy) * (yy - cy));
            float cov = (float)r + 0.5f - d;
            if (cov <= 0) continue;
            int a = (int)(cov * alpha);
            if (a > 0) pxa(xx, yy, c, a);
        }
    }
}

void gfx_circle_outline(int cx, int cy, int r, uint32_t c, int thick) {
    if (thick < 1) thick = 1;
    int y0 = cy - r - 1 < clip_y0 ? clip_y0 : cy - r - 1, y1 = cy + r + 1 > clip_y1 - 1 ? clip_y1 - 1 : cy + r + 1;
    int x0 = cx - r - 1 < clip_x0 ? clip_x0 : cx - r - 1, x1 = cx + r + 1 > clip_x1 - 1 ? clip_x1 - 1 : cx + r + 1;
    for (int yy = y0; yy <= y1; yy++) {
        for (int xx = x0; xx <= x1; xx++) {
            float d = sqrtf((float)(xx - cx) * (xx - cx) + (float)(yy - cy) * (yy - cy));
            float cov = fminf((float)r + 0.5f - d, d - (float)(r - thick) + 0.5f);
            if (cov <= 0) continue;
            pxa(xx, yy, c, cov >= 1 ? 255 : (int)(cov * 255));
        }
    }
}

void gfx_line(int x0, int y0, int x1, int y1, uint32_t c, int thick) {
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        if (thick <= 1) pxa(x0, y0, c, 255);
        else gfx_circle_a(x0, y0, thick / 2, c, 255);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

/* ---------------- text ---------------- */
static int utf8_next(const char **ps) {
    const unsigned char *s = (const unsigned char *)*ps;
    int c = *s++;
    if (c < 0x80) { *ps = (const char *)s; return c; }
    int n = 0, cp = 0;
    if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; n = 1; }
    else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; n = 2; }
    else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; n = 3; }
    else { *ps = (const char *)s; return '?'; }
    for (int i = 0; i < n; i++) {
        if ((*s & 0xC0) != 0x80) { *ps = (const char *)s; return '?'; }
        cp = (cp << 6) | (*s++ & 0x3F);
    }
    *ps = (const char *)s;
    return cp;
}

static int font_ready(int bold) {
    return bold ? have_bold : have_regular;
}

static float font_scale(int bold, int size) {
    return stbtt_ScaleForPixelHeight(bold ? &f_bold : &f_regular, (float)size);
}

static int font_ascent(int bold, int size) {
    float sc = font_scale(bold, size);
    int asc, desc, gap;
    stbtt_GetFontVMetrics(bold ? &f_bold : &f_regular, &asc, &desc, &gap);
    return (int)floorf(asc * sc + 0.5f);
}

static Glyph *glyph_get(int cp, int size, int bold) {
    if (!font_ready(bold) || size < 6 || size > 48) return NULL;
    uint32_t key = ((uint32_t)cp & 0x1FFFFF) | ((uint32_t)size << 21) | ((uint32_t)(bold ? 1 : 0) << 28);
    for (int i = 0; i < GLYPH_CACHE; i++) {
        if (gcache[i].key == key && key != 0) return &gcache[i];
    }
    Glyph *g = &gcache[gcache_next];
    gcache_next = (gcache_next + 1) % GLYPH_CACHE;
    if (g->bmp) { free(g->bmp); g->bmp = NULL; }
    memset(g, 0, sizeof *g);
    g->key = key;
    stbtt_fontinfo *f = bold ? &f_bold : &f_regular;
    float sc = font_scale(bold, size);
    int adv, lsb;
    stbtt_GetCodepointHMetrics(f, cp, &adv, &lsb);
    g->adv = (short)ceilf(adv * sc);
    int w = 0, h = 0, xoff = 0, yoff = 0;
    unsigned char *bmp = stbtt_GetCodepointBitmap(f, 0, sc, cp, &w, &h, &xoff, &yoff);
    if (bmp && w > 0 && h > 0) {
        g->bmp = bmp;
        g->w = (short)w; g->h = (short)h; g->xoff = (short)xoff; g->yoff = (short)yoff;
    } else if (bmp) {
        free(bmp);
    }
    return g;
}

static int text_w_internal(const char *s, int size, int bold) {
    if (!s || !*s) return 0;
    if (!font_ready(bold)) return (int)strlen(s) * (size / 2);
    int w = 0;
    const char *p = s;
    while (*p) {
        int cp = utf8_next(&p);
        Glyph *g = glyph_get(cp, size, bold);
        if (g) w += g->adv;
    }
    return w;
}

static void text_draw_internal(int x, int y, const char *s, int size, uint32_t c, int bold, int clipx, int clipw) {
    if (!s || !*s) return;
    if (!font_ready(bold)) return;
    int asc = font_ascent(bold, size);
    int pen = x;
    const char *p = s;
    while (*p) {
        int cp = utf8_next(&p);
        Glyph *g = glyph_get(cp, size, bold);
        if (!g) continue;
        if (g->bmp) {
            int gx = pen + g->xoff, gy = y + asc + g->yoff;
            for (int yy = 0; yy < g->h; yy++) {
                int py = gy + yy;
                if ((unsigned)py >= SCREEN_H) continue;
                for (int xx = 0; xx < g->w; xx++) {
                    int pxx = gx + xx;
                    if ((unsigned)pxx >= SCREEN_W) continue;
                    if (clipw > 0 && (pxx < clipx || pxx >= clipx + clipw)) continue;
                    int a = g->bmp[yy * g->w + xx];
                    if (a > 0) pxa(pxx, py, c, a);
                }
            }
        }
        pen += g->adv;
    }
}

int gfx_text_w(const char *s, int size, int bold) { return text_w_internal(s, size, bold); }

int gfx_text_w_clip(const char *s, int size, int bold, int maxw) {
    if (!s) return 0;
    int w = text_w_internal(s, size, bold);
    if (w <= maxw) return w;
    /* find how many bytes fit with an ellipsis */
    char tmp[512];
    copy_str(tmp, sizeof tmp, s);
    int ellw = text_w_internal("\xE2\x80\xA6", size, bold);
    size_t len = strlen(tmp);
    while (len > 0) {
        len--;
        while (len > 0 && ((unsigned char)tmp[len] & 0xC0) == 0x80) len--;
        tmp[len] = 0;
        if (text_w_internal(tmp, size, bold) + ellw <= maxw) break;
    }
    return text_w_internal(tmp, size, bold) + ellw;
}

void gfx_text_clip(int x, int y, int w, const char *s, int size, uint32_t c, int bold, int align) {
    if (!s) return;
    int tw = text_w_internal(s, size, bold);
    if (tw <= w) {
        int dx = x;
        if (align == 1) dx = x + (w - tw) / 2;
        else if (align == 2) dx = x + w - tw;
        text_draw_internal(dx, y, s, size, c, bold, 0, 0);
        return;
    }
    char tmp[512];
    copy_str(tmp, sizeof tmp, s);
    int ellw = text_w_internal("\xE2\x80\xA6", size, bold);
    size_t len = strlen(tmp);
    while (len > 0) {
        len--;
        while (len > 0 && ((unsigned char)tmp[len] & 0xC0) == 0x80) len--;
        tmp[len] = 0;
        if (text_w_internal(tmp, size, bold) + ellw <= w) break;
    }
    strncat(tmp, "\xE2\x80\xA6", sizeof tmp - strlen(tmp) - 1);
    int dx = x;
    if (align == 1) dx = x + (w - text_w_internal(tmp, size, bold)) / 2;
    else if (align == 2) dx = x + w - text_w_internal(tmp, size, bold);
    text_draw_internal(dx, y, tmp, size, c, bold, 0, 0);
}

void gfx_text(int x, int y, const char *s, int size, uint32_t c) {
    text_draw_internal(x, y, s, size, c, 0, 0, 0);
}
void gfx_text_bold(int x, int y, const char *s, int size, uint32_t c) {
    text_draw_internal(x, y, s, size, c, 1, 0, 0);
}

/* ---------------- images ---------------- */
int img_load_mem(const unsigned char *data, int len, Img *out) {
    if (!data || len <= 0 || !out) return 0;
    int w = 0, h = 0, comp = 0;
    unsigned char *px_ = stbi_load_from_memory(data, len, &w, &h, &comp, 4);
    if (!px_ || w <= 0 || h <= 0) { if (px_) stbi_image_free(px_); return 0; }
    out->rgba = px_;
    out->w = w; out->h = h;
    return 1;
}

int img_load_file(const char *path, Img *out) {
    size_t len = 0;
    char *d = read_file(path, &len);
    if (!d) return 0;
    int ok = img_load_mem((const unsigned char *)d, (int)len, out);
    free(d);
    return ok;
}

void img_free(Img *img) {
    if (img && img->rgba) { stbi_image_free(img->rgba); img->rgba = NULL; img->w = img->h = 0; }
}

void gfx_img_draw(const uint8_t *rgba, int iw, int ih, int x, int y, int w, int h, int radius) {
    if (!rgba || iw <= 0 || ih <= 0 || w <= 0 || h <= 0) return;
    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    int x1 = x + w > SCREEN_W ? SCREEN_W : x + w;
    int y1 = y + h > SCREEN_H ? SCREEN_H : y + h;
    for (int yy = y0; yy < y1; yy++) {
        for (int xx = x0; xx < x1; xx++) {
            float cov = 1.0f;
            if (radius > 0) {
                float d = rrect_dist(xx + 0.5f, yy + 0.5f, (float)x, (float)y, (float)w, (float)h, (float)radius);
                cov = 0.5f - d;
                if (cov <= 0) continue;
                if (cov > 1) cov = 1;
            }
            float fx = (float)(xx - x) * (float)iw / (float)w;
            float fy = (float)(yy - y) * (float)ih / (float)h;
            int ix = (int)fx, iy = (int)fy;
            if (ix < 0) ix = 0; if (ix >= iw) ix = iw - 1;
            if (iy < 0) iy = 0; if (iy >= ih) iy = ih - 1;
            const uint8_t *sp = rgba + ((size_t)iy * iw + ix) * 4;
            int a = (int)((sp[3] * cov * 255.0f) / 255.0f);
            if (a <= 0) continue;
            uint32_t c = ((uint32_t)sp[0] << 16) | ((uint32_t)sp[1] << 8) | sp[2];
            pxa(xx, yy, c, a);
        }
    }
}

void gfx_cover_placeholder(int cx, int cy, int r, uint32_t c1, uint32_t c2) {
    for (int yy = cy - r; yy <= cy + r; yy++) {
        if ((unsigned)yy >= SCREEN_H) continue;
        for (int xx = cx - r; xx <= cx + r; xx++) {
            if ((unsigned)xx >= SCREEN_W) continue;
            float d = sqrtf((float)(xx - cx) * (xx - cx) + (float)(yy - cy) * (yy - cy));
            float cov = (float)r + 0.5f - d;
            if (cov <= 0) continue;
            int t = (int)(((float)(xx - (cx - r)) / (float)(2 * r)) * 256.0f);
            uint32_t c = color_mix(c1, c2, t);
            pxa(xx, yy, c, cov >= 1 ? 255 : (int)(cov * 255));
        }
    }
    /* simple note */
    uint32_t ink = 0xFFFFFF;
    int a = (int)(r * 0.55f);
    gfx_circle_a(cx - a / 4, cy + a / 2, a / 5, ink, 210);
    gfx_circle_a(cx + a / 2, cy + a / 2 - a / 6, a / 5, ink, 210);
    gfx_fill_a(cx - a / 4 + a / 5 - 2, cy - a / 2, 4, a, ink, 210);
    gfx_fill_a(cx + a / 2 + a / 5 - 2, cy - a / 2 - a / 6, 4, a + a / 6, ink, 210);
    gfx_fill_a(cx - a / 4 + a / 5 - 2, cy - a / 2, a * 3 / 4 + a / 6, 5, ink, 210);
}
