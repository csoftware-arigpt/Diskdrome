/* ui.c - lightweight UI toolkit for the 360x360 round screen
 * SPDX-License-Identifier: CC-BY-NC-SA-4.0
 */
#include "app.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* round-screen safe zones:
 * header back button  (84,42) r=17 ; right button (276,42) r=17
 * list area           x=56..304 (w=248), y=66..300
 * title               x=106..254, y=30
 */

static int g_modal = 0;
static char g_toast[160];
static long long g_toast_until = 0;

void ui_begin(void) {
    gfx_clip_reset();
    gfx_clear(pal.bg);
}

void ui_header(const char *title, int show_back) {
    if (show_back) {
        gfx_circle(84, 42, 17, pal.surface);
        gfx_circle_outline(84, 42, 17, pal.border, 1);
        gfx_line(89, 35, 81, 42, pal.text, 2);
        gfx_line(81, 42, 89, 49, pal.text, 2);
    }
    if (title) gfx_text_clip(106, 31, 148, title, 18, pal.text, 1, 1);
}

void ui_header_right(const char *label, int active) {
    if (!label) return;
    gfx_circle(276, 42, 17, active ? pal.accent : pal.surface);
    gfx_circle_outline(276, 42, 17, active ? pal.accent : pal.border, 1);
    uint32_t tc = active ? pal.on_accent : pal.text;
    int tw = gfx_text_w(label, 10, 1);
    gfx_text_clip(276 - 16, 42 - 6, 32, label, 10, tc, 1, 1);
    (void)tw;
}

static void list_clamp(ListState *ls, int h, int rowh, int n) {
    int max_scroll = n * rowh - h;
    if (max_scroll < 0) max_scroll = 0;
    if (ls->scroll < 0) { ls->scroll = 0; ls->vel = 0; }
    if (ls->scroll > max_scroll) { ls->scroll = max_scroll; ls->vel = 0; }
}

void ui_list_draw(ListState *ls, const ListRow *rows, int n, int x, int y, int w, int h, int rowh, int selected) {
    list_clamp(ls, h, rowh, n);
    gfx_clip(x, y, w, h);
    for (int i = 0; i < n; i++) {
        int ry = y + i * rowh - ls->scroll;
        if (ry + rowh <= y || ry >= y + h) continue;
        const ListRow *r = &rows[i];
        int card_h = rowh - 4;
        uint32_t bg = pal.surface;
        if (i == selected) bg = pal.selected;
        if (ls->dragging && ls->press_idx == i && !ls->moved) bg = pal.raised;
        gfx_round(x, ry + 2, w, card_h, 12, bg);
        if (i == selected) gfx_round_outline(x, ry + 2, w, card_h, 12, pal.accent, 1);
        int tx = x + 12;
        if (r->color) {
            gfx_circle(x + 12, ry + rowh / 2, 4, r->color);
            tx = x + 24;
        }
        int rightw = 0;
        if (r->right && r->right[0]) {
            rightw = gfx_text_w(r->right, 12, 0) + 10;
            gfx_text_clip(x + w - rightw - 2, ry + rowh / 2 - 7, rightw, r->right, 12, pal.muted, 0, 2);
        }
        int maxw = x + w - rightw - 8 - tx;
        if (r->sub && r->sub[0]) {
            gfx_text_clip(tx, ry + 6, maxw, r->title ? r->title : "", 15, pal.text, 1, 0);
            gfx_text_clip(tx, ry + 24, maxw, r->sub, 11, pal.text2, 0, 0);
        } else {
            gfx_text_clip(tx, ry + rowh / 2 - 9, maxw, r->title ? r->title : "", 16, pal.text, 1, 0);
        }
    }
    gfx_clip_reset();
}

int ui_list_touch(ListState *ls, const TouchEv *ev, int x, int y, int w, int h, int rowh, int n) {
    if (ev->type == 0) {
        if (ev->x >= x && ev->x < x + w && ev->y >= y && ev->y < y + h) {
            ls->dragging = 1;
            ls->moved = 0;
            ls->long_fired = 0;
            ls->start_scroll = ls->scroll;
            ls->last_y = ev->y;
            ls->press_ms = now_ms();
            ls->last_ms = ls->press_ms;
            ls->vel = 0;
            ls->press_idx = (ev->y - y + ls->scroll) / rowh;
            if (ls->press_idx < 0 || ls->press_idx >= n) ls->press_idx = -1;
        } else {
            ls->press_idx = -1;
        }
        return -1;
    }
    if (ev->type == 1) {
        if (!ls->dragging) return -1;
        int dy = ev->y - ls->last_y;
        if (dy != 0) {
            long long t = now_ms();
            long long dt = t - ls->last_ms;
            if (dt < 1) dt = 1;
            int v = (int)(-(long long)dy * 16 / dt);
            if (v > 40) v = 40;
            if (v < -40) v = -40;
            ls->vel = (ls->vel * 2 + v) / 3;
            ls->scroll -= dy;
            ls->last_y = ev->y;
            ls->moved += dy < 0 ? -dy : dy;
            ls->last_ms = t;
            list_clamp(ls, h, rowh, n);
        }
        return -1;
    }
    if (ev->type == 2) {
        if (!ls->dragging) return -1;
        ls->dragging = 0;
        if (ls->moved < 12 && !ls->long_fired) {
            ls->vel = 0;
            int idx = ls->press_idx;
            ls->press_idx = -1;
            return idx;
        }
        ls->press_idx = -1;
        return -1;
    }
    return -1;
}

void ui_list_tick(ListState *ls, int y, int h, int rowh, int n) {
    (void)y;
    if (ls->dragging) return;
    if (ls->vel != 0) {
        ls->scroll += ls->vel;
        ls->vel = ls->vel * 86 / 100;
        if (ls->vel > -1 && ls->vel < 1) ls->vel = 0;
        list_clamp(ls, h, rowh, n);
    }
}

void ui_button(int x, int y, int w, int h, const char *label, int filled, int enabled) {
    int r = h / 2;
    if (filled) {
        gfx_round(x, y, w, h, r, enabled ? pal.accent : pal.track);
        gfx_text_clip(x + 6, y + (h - 13) / 2 - 1, w - 12, label ? label : "", 13,
                      enabled ? pal.on_accent : pal.muted, 1, 1);
    } else {
        gfx_round(x, y, w, h, r, pal.surface);
        gfx_round_outline(x, y, w, h, r, pal.border, 1);
        gfx_text_clip(x + 6, y + (h - 13) / 2 - 1, w - 12, label ? label : "", 13,
                      enabled ? pal.text : pal.muted, 1, 1);
    }
}

int ui_hit(int x, int y, int w, int h, int tx, int ty) {
    return tx >= x && tx < x + w && ty >= y && ty < y + h;
}

void ui_toast(const char *msg) {
    copy_str(g_toast, sizeof g_toast, msg ? msg : "");
    g_toast_until = now_ms() + 2400;
}

int ui_toast_active(void) { return g_toast[0] && now_ms() < g_toast_until; }

void ui_toast_draw(void) {
    if (!g_toast[0] || now_ms() >= g_toast_until) return;
    int tw = gfx_text_w(g_toast, 13, 0);
    int w = tw + 32;
    if (w > 260) w = 260;
    if (w < 80) w = 80;
    int x = 180 - w / 2, y = 270, h = 34;
    gfx_round(x, y, w, h, 17, pal.raised);
    gfx_round_outline(x, y, w, h, 17, pal.accent, 1);
    gfx_text_clip(x + 14, y + 9, w - 28, g_toast, 13, pal.text, 0, 1);
}

void ui_spinner(const char *msg) {
    gfx_round(78, 142, 204, 76, 18, pal.surface);
    gfx_round_outline(78, 142, 204, 76, 18, pal.border, 1);
    gfx_text_clip(90, 158, 180, msg ? msg : "Loading...", 15, pal.text, 1, 1);
    gfx_text_clip(90, 184, 180, "please wait", 11, pal.muted, 0, 1);
    gfx_flush_force();
}

void ui_progress(const char *title, const char *sub, int pct) {
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    gfx_round(56, 116, 248, 128, 20, pal.surface);
    gfx_round_outline(56, 116, 248, 128, 20, pal.border, 1);
    gfx_text_clip(72, 132, 216, title ? title : "", 15, pal.text, 1, 1);
    gfx_text_clip(72, 156, 216, sub ? sub : "", 11, pal.text2, 0, 1);
    gfx_round(84, 182, 192, 10, 5, pal.track);
    if (pct > 0) gfx_round(84, 182, 192 * pct / 100 < 6 ? 6 : 192 * pct / 100, 10, 5, pal.accent);
    char pb[16];
    snprintf(pb, sizeof pb, "%d%%", pct);
    gfx_text_clip(84, 200, 192, pb, 12, pal.muted, 0, 1);
    gfx_flush_force();
}

int ui_modal_open(void) { g_modal = 1; return 0; }
void ui_modal_close(void) { g_modal = 0; }
int ui_modal_active(void) { return g_modal; }

void ui_scrim(void) {
    gfx_fill_a(0, 0, SCREEN_W, SCREEN_H, pal.scrim, 170);
}

void ui_theme_preview(int idx, int x, int y, int w, int h) {
    Palette p;
    theme_get(idx, &p);
    gfx_round(x, y, w, h, 12, p.bg);
    gfx_round_outline(x, y, w, h, 12, p.border, 1);
    gfx_round(x + 8, y + 8, 34, h - 16, 8, p.surface);
    gfx_circle(x + 25, y + h / 2, 7, p.accent);
    gfx_text(x + 50, y + (h - 18) / 2, "Aa", 16, p.text);
    gfx_text(x + 84, y + (h - 18) / 2 + 3, "Abc", 12, p.text2);
    gfx_round(x + w - 38, y + h / 2 - 6, 26, 12, 6, p.accent);
}

/* ------------------------------------------------------------------ */
/* text edit modal with on-screen keyboard                            */
/* ------------------------------------------------------------------ */
static int te_active = 0, te_masked = 0, te_shift = 0, te_sym = 0;
static char *te_buf = NULL;
static size_t te_cap = 0;
static char te_title[64];

/* key-press animation + 5 s password reveal */
#define TE_PRESS_MS  190
#define TE_REVEAL_MS 5000
static long long te_press_ms = 0;
static int te_press_x = 0, te_press_y = 0, te_press_w = 0, te_press_h = 0;
static int te_press_action = -1, te_press_sym = 0;
static char te_press_label[10];
static long long te_reveal_until = 0;

enum { KA_CHAR = 0, KA_SHIFT, KA_BKSP, KA_MODE, KA_OK, KA_CANCEL, KA_SPACE };

typedef struct {
    int x, y, w, h;
    char label[10];
    char ch;
    int action;
} Key;

static int te_build_keys(Key *k) {
    int n = 0;
    const int w1 = 26, g1 = 2, x1 = 41;
    const int w2 = 28, g2 = 2, x2 = 46;
    const int y1 = 88, y2 = 130, y3 = 172, y4 = 214, kh = 38;
    if (!te_sym) {
        const char *r1 = te_shift ? "QWERTYUIOP" : "qwertyuiop";
        const char *r2 = te_shift ? "ASDFGHJKL" : "asdfghjkl";
        const char *r3 = te_shift ? "ZXCVBNM" : "zxcvbnm";
        for (int i = 0; i < 10; i++) {
            Key *q = &k[n++];
            q->x = x1 + i * (w1 + g1); q->y = y1; q->w = w1; q->h = kh;
            q->label[0] = r1[i]; q->label[1] = 0; q->ch = r1[i]; q->action = KA_CHAR;
        }
        for (int i = 0; i < 9; i++) {
            Key *q = &k[n++];
            q->x = x2 + i * (w2 + g2); q->y = y2; q->w = w2; q->h = kh;
            q->label[0] = r2[i]; q->label[1] = 0; q->ch = r2[i]; q->action = KA_CHAR;
        }
        {
            Key *q = &k[n++];
            q->x = 37; q->y = y3; q->w = 40; q->h = kh;
            snprintf(q->label, sizeof q->label, "Aa"); q->ch = 0; q->action = KA_SHIFT;
            for (int i = 0; i < 7; i++) {
                q = &k[n++];
                q->x = 79 + i * (27 + 2); q->y = y3; q->w = 27; q->h = kh;
                q->label[0] = r3[i]; q->label[1] = 0; q->ch = r3[i]; q->action = KA_CHAR;
            }
            q = &k[n++];
            q->x = 79 + 7 * 29 + 2; q->y = y3; q->w = 40; q->h = kh;
            snprintf(q->label, sizeof q->label, "DEL"); q->ch = 0; q->action = KA_BKSP;
        }
        {
            Key *q = &k[n++];
            q->x = 38; q->y = y4; q->w = 46; q->h = kh;
            snprintf(q->label, sizeof q->label, "123"); q->action = KA_MODE;
            q = &k[n++];
            q->x = 86; q->y = y4; q->w = 28; q->h = kh;
            snprintf(q->label, sizeof q->label, ","); q->ch = ','; q->action = KA_CHAR;
            q = &k[n++];
            q->x = 116; q->y = y4; q->w = 124; q->h = kh;
            snprintf(q->label, sizeof q->label, "space"); q->ch = ' '; q->action = KA_SPACE;
            q = &k[n++];
            q->x = 242; q->y = y4; q->w = 28; q->h = kh;
            snprintf(q->label, sizeof q->label, "."); q->ch = '.'; q->action = KA_CHAR;
            q = &k[n++];
            q->x = 272; q->y = y4; q->w = 50; q->h = kh;
            snprintf(q->label, sizeof q->label, "OK"); q->action = KA_OK;
        }
    } else {
        const char *r1 = "1234567890";
        const char *r2 = "-_:/.@&=%+";
        const char *r3 = "?!#~()[];,";
        for (int i = 0; i < 10; i++) {
            Key *q = &k[n++];
            q->x = x1 + i * (w1 + g1); q->y = y1; q->w = w1; q->h = kh;
            q->label[0] = r1[i]; q->label[1] = 0; q->ch = r1[i]; q->action = KA_CHAR;
        }
        for (int i = 0; i < 10; i++) {
            Key *q = &k[n++];
            q->x = x1 + i * (w1 + g1); q->y = y2; q->w = w1; q->h = kh;
            q->label[0] = r2[i]; q->label[1] = 0; q->ch = r2[i]; q->action = KA_CHAR;
        }
        for (int i = 0; i < 10; i++) {
            Key *q = &k[n++];
            q->x = x1 + i * (w1 + g1); q->y = y3; q->w = w1; q->h = kh;
            q->label[0] = r3[i]; q->label[1] = 0; q->ch = r3[i]; q->action = KA_CHAR;
        }
        {
            Key *q = &k[n++];
            q->x = 42; q->y = y4; q->w = 46; q->h = kh;
            snprintf(q->label, sizeof q->label, "ABC"); q->action = KA_MODE;
            q = &k[n++];
            q->x = 90; q->y = y4; q->w = 120; q->h = kh;
            snprintf(q->label, sizeof q->label, "space"); q->ch = ' '; q->action = KA_SPACE;
            q = &k[n++];
            q->x = 212; q->y = y4; q->w = 50; q->h = kh;
            snprintf(q->label, sizeof q->label, "DEL"); q->action = KA_BKSP;
            q = &k[n++];
            q->x = 264; q->y = y4; q->w = 50; q->h = kh;
            snprintf(q->label, sizeof q->label, "OK"); q->action = KA_OK;
        }
    }
    {
        Key *q = &k[n++];
        q->x = 130; q->y = 260; q->w = 100; q->h = 34;
        snprintf(q->label, sizeof q->label, "Cancel"); q->action = KA_CANCEL;
    }
    return n;
}

int ui_text_edit(const char *title, char *value, size_t cap, int masked) {
    te_active = 1; te_masked = masked; te_shift = 0; te_sym = 0;
    te_buf = value; te_cap = cap;
    te_press_action = -1;
    te_reveal_until = 0;
    copy_str(te_title, sizeof te_title, title ? title : "");
    ui_modal_open();
    return 0;
}

int ui_text_edit_active(void) { return te_active; }

int ui_text_edit_busy(void) {
    return te_active && te_press_action >= 0 &&
           now_ms() - te_press_ms < TE_PRESS_MS + 40;
}

void ui_text_edit_close(void) {
    te_active = 0;
    te_press_action = -1;
    te_reveal_until = 0;
    ui_modal_close();
}

static void te_append(char c) {
    if (!te_buf || !te_cap) return;
    size_t l = strlen(te_buf);
    if (l + 1 >= te_cap) return;
    te_buf[l] = c;
    te_buf[l + 1] = 0;
}

static void te_backspace(void) {
    if (!te_buf) return;
    size_t l = strlen(te_buf);
    if (l == 0) return;
    l--;
    while (l > 0 && ((unsigned char)te_buf[l] & 0xC0) == 0x80) l--;
    te_buf[l] = 0;
}

int ui_text_edit_touch(const TouchEv *ev) {
    if (!te_active || !ev) return 0;
    if (ev->type != 0) return 0;
    /* eye button inside the password field: reveal for 5 s, tap again to hide */
    if (te_masked && ui_hit(249, 46, 28, 28, ev->x, ev->y)) {
        long long now = now_ms();
        te_reveal_until = (now < te_reveal_until) ? 0 : now + TE_REVEAL_MS;
        return 0;
    }
    Key keys[44];
    int n = te_build_keys(keys);
    for (int i = 0; i < n; i++) {
        Key *q = &keys[i];
        if (!ui_hit(q->x, q->y, q->w, q->h, ev->x, ev->y)) continue;
        te_press_ms = now_ms();
        te_press_x = q->x; te_press_y = q->y; te_press_w = q->w; te_press_h = q->h;
        te_press_action = q->action; te_press_sym = te_sym;
        copy_str(te_press_label, sizeof te_press_label, q->label);
        switch (q->action) {
            case KA_CHAR:
                te_append(q->ch);
                if (te_shift) te_shift = 0;
                break;
            case KA_SPACE: te_append(' '); break;
            case KA_SHIFT: te_shift = !te_shift; break;
            case KA_BKSP: te_backspace(); break;
            case KA_MODE: te_sym = !te_sym; break;
            case KA_OK:
                ui_text_edit_close();
                return 1;
            case KA_CANCEL:
                ui_text_edit_close();
                return -1;
            default: break;
        }
        return 0;
    }
    return 0;
}

/* animated highlight drawn on top of the key that was just pressed */
static void te_draw_pressed_key(long long now) {
    if (te_press_action < 0) return;
    long long dt = now - te_press_ms;
    if (dt < 0 || dt >= TE_PRESS_MS) return;
    int p = (int)(dt * 256 / TE_PRESS_MS);   /* 0..255 */
    int e = 256 - p;                         /* fade weight 256 -> 0 */
    int inset = 1 + (e * 3) / 256;           /* 4 -> 1 px, pressed-in look */
    int x = te_press_x + inset, y = te_press_y + inset;
    int w = te_press_w - 2 * inset, h = te_press_h - 2 * inset;
    int r = 8 - inset / 2;
    int act = te_press_action;
    int t = (e * 235) / 256;                 /* highlight mix */
    uint32_t base = pal.raised, base_tc = pal.text, hl = pal.accent;
    if (act == KA_OK) { base = pal.accent; base_tc = pal.on_accent; hl = pal.text; }
    else if (act == KA_CANCEL) { base = pal.surface; base_tc = pal.text2; }
    else if (act == KA_MODE || act == KA_BKSP) { base = pal.surface; }
    else if (act == KA_SHIFT && te_shift) { base = pal.accent; base_tc = pal.on_accent; hl = pal.text; }
    uint32_t bg = color_mix(base, hl, t);
    uint32_t tc = color_mix(base_tc, hl == pal.text ? pal.bg : pal.on_accent, t);
    gfx_round(x, y, w, h, r, bg);
    if (act == KA_CHAR || act == KA_SPACE) gfx_round_outline(x, y, w, h, r, pal.border, 1);
    int special = act != KA_CHAR && act != KA_SPACE;
    int size = 15;
    if (special || act == KA_SPACE) size = (te_press_w < 46) ? 10 : 12;
    else if (te_press_sym) size = 14;
    int ty = y + (h - size - 2) / 2;
    gfx_text_clip(x + 1, ty, w - 2, te_press_label, size, tc, act == KA_OK || act == KA_CHAR, 1);
}

void ui_text_edit_draw(void) {
    if (!te_active) return;
    long long now = now_ms();
    int revealed = te_masked && now < te_reveal_until;
    ui_scrim();
    gfx_text_clip(96, 24, 168, te_title, 12, pal.text2, 1, 1);
    gfx_round(80, 42, 200, 36, 18, pal.surface);
    gfx_round_outline(80, 42, 200, 36, 18, pal.accent, 1);
    char shown[300];
    if (te_masked && !revealed) {
        int cnt = utf8_len(te_buf ? te_buf : "");
        if (cnt > 24) cnt = 24;
        int o = 0;
        for (int i = 0; i < cnt && o + 4 < (int)sizeof shown; i++) {
            /* bullet U+2022: E2 80 A2 */
            shown[o++] = (char)0xE2; shown[o++] = (char)0x80; shown[o++] = (char)0xA2;
        }
        shown[o] = 0;
    } else {
        copy_str(shown, sizeof shown, te_buf ? te_buf : "");
    }
    int tw = gfx_text_w(shown, 14, 0);
    int maxw = te_masked ? 152 : 176;
    int clipw = te_masked ? 156 : 180;
    int xoff = 0;
    if (tw > maxw) xoff = tw - maxw;
    gfx_clip(90, 46, clipw, 28);
    gfx_text(92 - xoff, 52, shown, 14, shown[0] ? pal.text : pal.muted);
    int cx = 92 - xoff + (tw > maxw ? maxw : tw);
    if ((now / 500) % 2 == 0) gfx_fill(cx + 1, 50, 2, 20, pal.accent);
    gfx_clip_reset();
    if (te_masked) {
        /* eye toggle: tap to reveal the password for 5 seconds */
        int ex = 263, ey = 60;
        if (revealed) {
            gfx_circle(ex, ey, 14, pal.accent);
        } else {
            gfx_circle(ex, ey, 14, pal.raised);
            gfx_circle_outline(ex, ey, 14, pal.border, 1);
        }
        uint32_t ic = revealed ? pal.on_accent : pal.text2;
        gfx_circle_outline(ex, ey, 8, ic, 2);
        gfx_circle(ex, ey, 3, ic);
        if (revealed) gfx_line(ex - 7, ey + 7, ex + 7, ey - 7, ic, 2);
    }
    Key keys[44];
    int n = te_build_keys(keys);
    for (int i = 0; i < n; i++) {
        Key *q = &keys[i];
        int special = q->action != KA_CHAR && q->action != KA_SPACE;
        uint32_t bg = pal.raised, tc = pal.text;
        if (q->action == KA_OK) { bg = pal.accent; tc = pal.on_accent; }
        else if (q->action == KA_CANCEL) { bg = pal.surface; tc = pal.text2; }
        else if (q->action == KA_SHIFT && te_shift) { bg = pal.accent; tc = pal.on_accent; }
        else if (q->action == KA_MODE || q->action == KA_BKSP) { bg = pal.surface; }
        gfx_round(q->x, q->y, q->w, q->h, 8, bg);
        if (q->action == KA_CHAR || q->action == KA_SPACE) gfx_round_outline(q->x, q->y, q->w, q->h, 8, pal.border, 1);
        int size = 15;
        if (special || q->action == KA_SPACE) size = (q->w < 46) ? 10 : 12;
        else if (te_sym) size = 14;
        int ty = q->y + (q->h - size - 2) / 2;
        gfx_text_clip(q->x + 1, ty, q->w - 2, q->label, size, tc, q->action == KA_OK || q->action == KA_CHAR, 1);
    }
    te_draw_pressed_key(now);
}
