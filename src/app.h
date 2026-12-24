/* Diskdrome - common declarations
 * SPDX-License-Identifier: CC-BY-NC-SA-4.0
 */
#ifndef APP_H
#define APP_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define SCREEN_W 360
#define SCREEN_H 360

#define APP_ROOT      "/tmp/sdcard/Diskdrome"
#define LEGACY_ROOT   "/tmp/sdcard/NavidromeDisc"   /* pre-rename data folder (migrated once) */
#define CFG_PATH      APP_ROOT "/config.enc"
#define THEME_PATH    APP_ROOT "/theme.cfg"
#define STATE_PATH    APP_ROOT "/state.dat"      /* legacy stock-player queue (cleaned up) */
#define DL_MAP_PATH   APP_ROOT "/downloads.map"
#define CACHE_DIR     APP_ROOT "/cache"          /* legacy audio/cover cache (cleaned up) */
#define AUDIO_CACHE   CACHE_DIR "/audio"
#define COVER_CACHE   CACHE_DIR "/covers"
#define MUSIC_DIR     "/tmp/sdcard"              /* stock player library root on the SD card */

typedef struct {
    uint32_t bg, surface, raised, text, text2, muted, accent, on_accent,
             border, danger, success, track, selected, scrim;
} Palette;

extern Palette pal;
extern int g_theme;

typedef struct {
    char local_url[192];
    char global_url[192];
    char user[64];
    char pass[128];
    int  server_mode;   /* 0 auto, 1 local, 2 global */
    int  scrobble;      /* 1 on */
    int  cache_mb;      /* audio cache budget */
} Config;

extern Config cfg;

/* ---- util.c ---- */
long long now_ms(void);
long long now_unix_ms(void);
void sleep_ms(int ms);
void copy_str(char *dst, size_t n, const char *src);
int  ends_with_ci(const char *s, const char *suf);
void sanitize_fname(const char *in, char *out, size_t outn);
int  mkdir_p(const char *path);
int  file_exists(const char *path);
long file_size(const char *path);
char *read_file(const char *path, size_t *len);
int  write_file_atomic(const char *path, const void *data, size_t len);
void fmt_time_ms(int ms, char *out, size_t n);
uint32_t color_mix(uint32_t a, uint32_t b, int t);       /* t 0..256 */
uint32_t color_alpha(uint32_t fg, uint32_t bg, int a);   /* a 0..255 */
int  utf8_len(const char *s);
void utf8_trunc(char *s, size_t maxbytes);
int  parse_int(const char *s, int def);

/* ---- gfx.c ---- */
int  gfx_init(const char *font_dir);
void gfx_shutdown(void);
void gfx_flush(void);
void gfx_flush_force(void);
void gfx_clear(uint32_t c);
void gfx_fill(int x, int y, int w, int h, uint32_t c);
void gfx_fill_a(int x, int y, int w, int h, uint32_t c, int alpha);
void gfx_round(int x, int y, int w, int h, int r, uint32_t c);
void gfx_round_a(int x, int y, int w, int h, int r, uint32_t c, int alpha);
void gfx_round_outline(int x, int y, int w, int h, int r, uint32_t c, int thick);
void gfx_circle(int cx, int cy, int r, uint32_t c);
void gfx_circle_a(int cx, int cy, int r, uint32_t c, int alpha);
void gfx_circle_outline(int cx, int cy, int r, uint32_t c, int thick);
void gfx_line(int x0, int y0, int x1, int y1, uint32_t c, int thick);
void gfx_text(int x, int y, const char *s, int size, uint32_t c);
void gfx_text_bold(int x, int y, const char *s, int size, uint32_t c);
int  gfx_text_w(const char *s, int size, int bold);
int  gfx_text_w_clip(const char *s, int size, int bold, int maxw);
void gfx_text_clip(int x, int y, int w, const char *s, int size, uint32_t c, int bold, int align);
void gfx_img_draw(const uint8_t *rgba, int iw, int ih, int x, int y, int w, int h, int radius);
void gfx_cover_placeholder(int cx, int cy, int r, uint32_t c1, uint32_t c2);
void gfx_clip(int x, int y, int w, int h);
void gfx_clip_reset(void);

typedef struct { uint8_t *rgba; int w, h; } Img;
int  img_load_file(const char *path, Img *out);
int  img_load_mem(const unsigned char *data, int len, Img *out);
void img_free(Img *img);

/* ---- input.c ---- */
typedef struct { int type; int x, y; } TouchEv; /* 0 down, 1 move, 2 up */
int  input_init(void);
void input_shutdown(void);
int  input_poll_touch(TouchEv *ev);
void input_set_awake(int awake);
int  input_poll_key(int *key, int *value); /* disc_hw key events (x2000_key) */
int  input_poll_key_raw(unsigned int *code, int *value); /* raw evdev key code/value */
int  input_take_power_longpress(void);    /* 1 once after power key held ~2.5 s */

/* ---- theme.c ---- */
int  theme_count(void);
const char *theme_name(int i);
void theme_get(int i, Palette *out);
void theme_apply(int i);
void theme_load(void);
void theme_save(int i);

/* ---- config.c ---- */
void config_defaults(void);
int  config_load(void);
int  config_save(void);
int  is_http_url(const char *s);
void device_fp(char *out, size_t n);

/* ---- http.c ---- */
typedef struct { char *data; size_t len, cap; int max; } Buf;
void buf_init(Buf *b, int max);
void buf_free(Buf *b);
int  buf_append(Buf *b, const void *data, size_t len);
typedef int (*HttpProgress)(void *ud, long long dltotal, long long dlnow, long long ultotal, long long ulnow);
/* streaming body callback: return 0 continue, >0 stop (success), <0 error */
typedef int (*HttpChunkFn)(void *ud, const char *data, size_t len);
int  http_get(const char *url, Buf *out, int timeout_s, int connect_timeout_s, HttpProgress prog, void *ud, int *http_code);
int  http_get_stream(const char *url, int timeout_s, int connect_timeout_s, HttpChunkFn fn, void *ud, int *http_code);
int  http_download(const char *url, const char *path, int timeout_s, HttpProgress prog, void *ud, long long *got, long long *total, int *http_code);
void url_encode(const char *in, char *out, size_t outn);
void md5_hex(const char *s, char *out33);

/* ---- subsonic.c ---- */
typedef struct {
    char id[64], name[200], cover[80], artist[200], artist_id[64], year[8];
    int  song_count;
} Album;

typedef struct {
    char id[64], title[220], album[200], album_id[64], artist[200], artist_id[64];
    char suffix[12], cover[80];
    int  duration_ms;
    int  track;
} Song;

typedef struct { char id[64], name[200]; int albums; } Artist;
typedef struct { char id[64], name[200]; int songs; } Playlist;

typedef struct {
    Album    *albums;  int nalbums;
    Song     *songs;   int nsongs;
    Artist   *artists; int nartists;
    Playlist *pls;     int npls;
} Results;

void results_free(Results *r);
int  server_ping(int connect_timeout_ms, int total_ms);
const char *server_base(void);
int  server_is_local(void);
void server_invalidate(void);
const char *server_status_text(void);
const char *api_last_error(void);
int  api_album_list(const char *type, int size, int offset, Results *out);
int  api_artists(Results *out);
int  api_artist_albums(const char *id, Results *out);
int  api_album_songs(const char *id, Album *al, Results *out);
int  api_playlists(Results *out);
int  api_playlist_songs(const char *id, Results *out);
int  api_starred(Results *out);
int  api_search(const char *query, Results *out);
int  api_scrobble(const char *id, int submission, long long when_ms);
int  api_song_url(const char *id, const char *suffix, char *out, size_t outn);
int  api_cover_fetch(const char *cover_id, char *out, size_t outn);

/* ---- ui.c ---- */
typedef struct {
    int scroll, vel, dragging, moved, start_scroll, last_y;
    long long press_ms, last_ms;
    int press_idx;
    int long_fired;
    int content_h;
} ListState;

typedef struct {
    const char *title;
    const char *sub;
    const char *right;
    int         id;
    uint32_t    color;   /* 0 = default, else accent dot colour */
} ListRow;

void ui_begin(void);
void ui_header(const char *title, int show_back);
void ui_header_right(const char *label, int active);
void ui_list_draw(ListState *ls, const ListRow *rows, int n, int x, int y, int w, int h, int rowh, int selected);
int  ui_list_touch(ListState *ls, const TouchEv *ev, int x, int y, int w, int h, int rowh, int n);
void ui_list_tick(ListState *ls, int y, int h, int rowh, int n);
void ui_button(int x, int y, int w, int h, const char *label, int filled, int enabled);
void ui_toast(const char *msg);
void ui_toast_draw(void);
int  ui_toast_active(void);
void ui_spinner(const char *msg);
void ui_progress(const char *title, const char *sub, int pct);
int  ui_hit(int x, int y, int w, int h, int tx, int ty);
int  ui_modal_open(void);
void ui_modal_close(void);
int  ui_modal_active(void);
void ui_scrim(void);
int  ui_text_edit(const char *title, char *value, size_t cap, int masked);
int  ui_text_edit_active(void);
int  ui_text_edit_busy(void);
void ui_text_edit_draw(void);
int  ui_text_edit_touch(const TouchEv *ev);
void ui_text_edit_close(void);
void ui_theme_preview(int idx, int x, int y, int w, int h);

/* ---- diskdrome.c ---- */
int diskdrome_main(void);

#endif
