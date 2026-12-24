/* input.c - capacitive touch (cst816t) via evdev + hardware keys via libdisc_hw
 * SPDX-License-Identifier: CC-BY-NC-SA-4.0
 */
#include "app.h"
#include "disc_hw.h"
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/ioctl.h>
#include <linux/input.h>

static int tfd = -1;
static int kfd = -1;
static int raw_x = 180, raw_y = 180;
static int raw_down = 0, emitted_down = 0;
static int dirty = 0;

static int open_touch(void) {
    for (int i = 0; i < 8; i++) {
        char path[64], name[128];
        snprintf(path, sizeof path, "/dev/input/event%d", i);
        int fd = open(path, O_RDONLY | O_NONBLOCK);
        if (fd < 0) continue;
        memset(name, 0, sizeof name);
        if (ioctl(fd, EVIOCGNAME(sizeof name - 1), name) >= 0 && strstr(name, "cst816")) {
            fprintf(stderr, "input: touch %s (%s)\n", path, name);
            return fd;
        }
        close(fd);
    }
    return open("/dev/input/event1", O_RDONLY | O_NONBLOCK);
}

int input_init(void) {
    tfd = open_touch();
    kfd = disc_hw_keys_open();
    return (tfd >= 0 || kfd >= 0) ? 0 : -1;
}

void input_shutdown(void) {
    if (tfd >= 0) close(tfd);
    tfd = -1;
    if (kfd >= 0) close(kfd);
    kfd = -1;
}

void input_set_awake(int awake) { (void)awake; }

static void logical(int *x, int *y) {
    int lx = SCREEN_W - 1 - raw_x;
    int ly = SCREEN_H - 1 - raw_y;
    if (lx < 0) lx = 0; if (lx >= SCREEN_W) lx = SCREEN_W - 1;
    if (ly < 0) ly = 0; if (ly >= SCREEN_H) ly = SCREEN_H - 1;
    *x = lx; *y = ly;
}

int input_poll_touch(TouchEv *ev) {
    if (tfd < 0) return 0;
    struct input_event in;
    for (int n = 0; n < 128; n++) {
        ssize_t r = read(tfd, &in, sizeof in);
        if (r != (ssize_t)sizeof in) break;
        if (in.type == EV_ABS) {
            if (in.code == ABS_X || in.code == ABS_MT_POSITION_X) { raw_x = in.value; dirty = 1; }
            else if (in.code == ABS_Y || in.code == ABS_MT_POSITION_Y) { raw_y = in.value; dirty = 1; }
            else if (in.code == ABS_MT_TRACKING_ID) { raw_down = in.value >= 0; dirty = 1; }
        } else if (in.type == EV_KEY) {
            if (in.code == BTN_TOUCH) { raw_down = in.value != 0; dirty = 1; }
        } else if (in.type == EV_SYN && in.code == SYN_REPORT) {
            if (dirty && raw_down != emitted_down) {
                emitted_down = raw_down;
                logical(&ev->x, &ev->y);
                ev->type = emitted_down ? 0 : 2;
                dirty = 0;
                return 1;
            }
            if (dirty && emitted_down) {
                logical(&ev->x, &ev->y);
                ev->type = 1;
                dirty = 0;
                return 1;
            }
            dirty = 0;
        }
    }
    return 0;
}

/* raw power key codes reported by x2000_key: 259 short, 264/265 long/double */
static long long g_pwr_down_ms = 0;
static int g_pwr_long = 0;

int input_poll_key_raw(unsigned int *code, int *value) {
    if (kfd < 0) return 0;
    unsigned int c = 0;
    int val = 0;
    int r = disc_hw_keys_read(kfd, &c, &val);
    if (r != 1) return 0;
    if (c == 259 || c == 264 || c == 265) {
        long long now = now_ms();
        if (c == 264 || c == 265) {
            g_pwr_long = 1;
        } else if (val == 1) {
            if (g_pwr_down_ms == 0) g_pwr_down_ms = now;
            else if (now - g_pwr_down_ms >= 2000) g_pwr_long = 1;
        } else if (val == 2) {
            if (g_pwr_down_ms && now - g_pwr_down_ms >= 2000) g_pwr_long = 1;
        } else {
            if (g_pwr_down_ms && now - g_pwr_down_ms >= 2500) g_pwr_long = 1;
            g_pwr_down_ms = 0;
        }
    }
    if (code) *code = c;
    if (value) *value = val;
    return 1;
}

int input_take_power_longpress(void) {
    int r = g_pwr_long;
    g_pwr_long = 0;
    return r;
}

/* returns 1 and sets key (DISC_HW_KEY_*) / value (1 press, 0 release) when a key event is available */
int input_poll_key(int *key, int *value) {
    unsigned int code = 0;
    int val = 0;
    if (!input_poll_key_raw(&code, &val)) return 0;
    disc_hw_key k = disc_hw_key_from_code(code);
    if (k != DISC_HW_KEY_UNKNOWN) {
        if (key) *key = (int)k;
        if (value) *value = val;
        return 1;
    }
    return 0;
}
