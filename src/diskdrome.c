/* diskdrome.c - Diskdrome: Navidrome (Subsonic) downloader for the FiiO Snowsky Disc
 *
 * The stock player cannot stream URLs, so this app is a browser + downloader:
 * browse albums / artists / playlists / search on a Navidrome server and save
 * tracks or whole albums to the SD card in the stock library layout
 * (/tmp/sdcard/<Artist>/<Album>/<NN - Title>.<ext>), where the stock player
 * picks them up on its next scan.  No playback happens inside this app.
 *
 * SPDX-License-Identifier: CC-BY-NC-SA-4.0
 */
#include "app.h"
#include "disc_hw.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <signal.h>
#include <dirent.h>
#include <math.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <net/if.h>
#include <netinet/in.h>
#include <arpa/inet.h>

/* ------------------------------------------------------------------ */
/* screens & shared state                                             */
/* ------------------------------------------------------------------ */
enum {
    SCR_HOME = 0, SCR_ALBUMLIST, SCR_ARTISTS, SCR_ARTIST, SCR_ALBUM,
    SCR_PLAYLISTS, SCR_PLAYLIST, SCR_STARRED, SCR_SEARCH, SCR_DOWNLOADS,
    SCR_SETTINGS, SCR_THEMES
};

enum {
    H_RECENT_ADDED = 1, H_RECENT_PLAYED, H_FREQUENT, H_ALBUMS,
    H_ARTISTS, H_PLAYLISTS, H_STARRED, H_SEARCH, H_DOWNLOADS, H_SETTINGS
};

#define ROW_ALBUM_DL      9001
#define ROW_ALBUM_ARTIST  9002
#define ROW_ARTIST_DLALL  9003
#define ROW_PLAYLIST_DL   9004

#define ROW_ALBUM_BASE  10000
#define ROW_ARTIST_BASE 20000

#define ROWH   52
#define LIST_X 56
#define LIST_Y 66
#define LIST_W 248
#define LIST_H 234
#define MAX_ROWS 800
#define MAX_DL 1200
#define MAX_TASKS 600
#define NAV_MAX 16

typedef struct {
    int screen;
    char title[64];
    char list_type[32];
    char artist_id[64];
    char album_id[64];
    char album_artist[200];
    char album_artist_id[64];
    char playlist_id[64];
    char search_q[128];
} NavEntry;

typedef struct {
    char song_id[64];
    char path[512];
    char artist[200];
    char album[200];
    char title[220];
    int  duration_ms;
    char suffix[12];
    char cover[80];
} DlItem;

typedef struct { DlItem it; int state, pct; } DlTask;

static volatile sig_atomic_t g_quit = 0;
static int g_dirty = 1;
static int g_need_load = 0;
static long long g_last_draw_ms = 0;
static int g_toast_was = 0;

static NavEntry g_nav[NAV_MAX];
static int g_nav_n = 0;

static Results g_res;
static Album g_album;
static int g_load_err = 0;
static char g_err_msg[160];
static int g_nrows = 0;
static ListRow g_rows[MAX_ROWS];
static char g_rtitle[MAX_ROWS][224];
static char g_rsub[MAX_ROWS][224];
static char g_rright[MAX_ROWS][24];
static ListState g_ls;

static DlItem g_dl[MAX_DL];
static int g_dl_n = 0;
static DlTask g_tasks[MAX_TASKS];
static int g_task_n = 0;
static int g_dl_cur = -1;
static pid_t g_dl_pid = -1;
static int g_dl_pipe = -1;
static int g_dl_rows_dirty = 0;

/* song action sheet (opened from track rows outside an album screen) */
static int g_sheet_open = 0;
static Song g_sheet_song;

static long long g_wifi_kick_ms = 0;
static int g_wifi_script_ran = 0;

/* ui side (defined below) */
static int cur_screen(void);
static void draw_spinner_frame(const char *title);
static void build_rows(void);

static void on_sig(int s) { (void)s; g_quit = 1; }

static int hit_circle(int cx, int cy, int r, int x, int y) {
    int dx = x - cx, dy = y - cy;
    return dx * dx + dy * dy <= r * r;
}

/* ------------------------------------------------------------------ */
/* paths & small helpers                                              */
/* ------------------------------------------------------------------ */
static void suffix_ext(const char *suffix, char *out, size_t outn) {
    char s[8];
    int o = 0;
    for (const unsigned char *p = (const unsigned char *)(suffix ? suffix : ""); *p && o < 5; p++)
        if (isalnum(*p)) s[o++] = (char)tolower(*p);
    s[o] = 0;
    if (!o) snprintf(out, outn, ".mp3");
    else snprintf(out, outn, ".%s", s);
}

static void rm_rf(const char *path) {
    struct stat st;
    if (lstat(path, &st) != 0) return;
    if (S_ISDIR(st.st_mode)) {
        DIR *d = opendir(path);
        if (d) {
            struct dirent *de;
            char child[700];
            while ((de = readdir(d)) != NULL) {
                if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
                snprintf(child, sizeof child, "%s/%s", path, de->d_name);
                rm_rf(child);
            }
            closedir(d);
        }
        rmdir(path);
    } else {
        unlink(path);
    }
}

/* one-time copy of settings from the pre-rename NavidromeDisc folder */
static void migrate_file(const char *src, const char *dst) {
    if (file_exists(dst) || !file_exists(src)) return;
    size_t len = 0;
    char *d = read_file(src, &len);
    if (!d) return;
    write_file_atomic(dst, d, len);
    free(d);
}

static void migrate_legacy_settings(void) {
    mkdir_p(APP_ROOT);
    migrate_file(LEGACY_ROOT "/config.enc", CFG_PATH);
    migrate_file(LEGACY_ROOT "/theme.cfg", THEME_PATH);
    migrate_file(LEGACY_ROOT "/downloads.map", DL_MAP_PATH);
}

/* remove caches and queue state left behind by older releases */
static void cleanup_legacy_cache(void) {
    rm_rf(LEGACY_ROOT "/cache");
    unlink(LEGACY_ROOT "/state.dat");
    rm_rf(CACHE_DIR);
    unlink(STATE_PATH);
}

static int cfg_configured(void) {
    return cfg.user[0] && (cfg.local_url[0] || cfg.global_url[0]);
}

static void clean_tab(char *s) {
    for (; *s; s++) if (*s == '\t' || *s == '\n' || *s == '\r') *s = ' ';
}

/* ------------------------------------------------------------------ */
/* wifi                                                               */
/* ------------------------------------------------------------------ */
static int wifi_has_ip(void) {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return 0;
    struct ifreq ifr;
    memset(&ifr, 0, sizeof ifr);
    strncpy(ifr.ifr_name, "wlan0", IFNAMSIZ - 1);
    int ok = 0;
    if (ioctl(fd, SIOCGIFADDR, &ifr) == 0) {
        struct sockaddr_in *sin = (struct sockaddr_in *)&ifr.ifr_addr;
        ok = sin->sin_addr.s_addr != 0;
    }
    close(fd);
    return ok;
}

/* run wifi_up.sh detached (double fork) so wpa_supplicant/udhcpc outlive us */
static void wifi_spawn_script(void) {
    pid_t p = fork();
    if (p != 0) {
        if (p > 0) { int st; waitpid(p, &st, 0); }
        return;
    }
    setsid();
    int nul = open("/dev/null", O_RDWR);
    if (nul >= 0) { dup2(nul, 0); dup2(nul, 1); dup2(nul, 2); if (nul > 2) close(nul); }
    pid_t q = fork();
    if (q == 0) {
        execl("/bin/sh", "sh", "-c", "/usr/bin/wifi_up.sh >/dev/null 2>&1 </dev/null", (char *)NULL);
        _exit(127);
    }
    _exit(q > 0 ? 0 : 1);
}

static void wifi_kick(void) {
    if (wifi_has_ip()) return;
    long long now = now_ms();
    if (!g_wifi_script_ran || now - g_wifi_kick_ms > 15000) {
        wifi_spawn_script();
        g_wifi_script_ran = 1;
        g_wifi_kick_ms = now;
    }
}

static int wifi_ensure(int wait_ms) {
    if (wifi_has_ip()) return 1;
    wifi_kick();
    long long end = now_ms() + wait_ms;
    while (now_ms() < end) {
        sleep_ms(100);
        if (wifi_has_ip()) return 1;
    }
    return wifi_has_ip();
}

/* ------------------------------------------------------------------ */
/* downloads map (downloads.map, 8 TSV fields)                        */
/* ------------------------------------------------------------------ */
static void dl_map_save(void) {
    mkdir_p(APP_ROOT);
    Buf b;
    buf_init(&b, 1024 * 1024);
    char line[1600];
    for (int i = 0; i < g_dl_n; i++) {
        DlItem it = g_dl[i];
        clean_tab(it.song_id); clean_tab(it.path); clean_tab(it.artist);
        clean_tab(it.album); clean_tab(it.title); clean_tab(it.suffix); clean_tab(it.cover);
        int n = snprintf(line, sizeof line, "%s\t%s\t%s\t%s\t%s\t%d\t%s\t%s\n",
                         it.song_id, it.path, it.artist, it.album, it.title,
                         it.duration_ms, it.suffix, it.cover);
        if (n > 0) buf_append(&b, line, (size_t)n);
    }
    if (b.data) write_file_atomic(DL_MAP_PATH, b.data, b.len);
    buf_free(&b);
}

static void dl_map_load(void) {
    g_dl_n = 0;
    size_t len = 0;
    char *d = read_file(DL_MAP_PATH, &len);
    if (!d) return;
    char *save = NULL;
    for (char *ln = strtok_r(d, "\n", &save); ln && g_dl_n < MAX_DL; ln = strtok_r(NULL, "\n", &save)) {
        if (!ln[0]) continue;
        char *f[8];
        int nf = 0;
        char *p = ln;
        while (nf < 8) {
            f[nf++] = p;
            char *t = strchr(p, '\t');
            if (!t) break;
            *t = 0;
            p = t + 1;
        }
        if (nf < 2 || !f[0][0] || !f[1][0]) continue;
        DlItem *it = &g_dl[g_dl_n];
        memset(it, 0, sizeof *it);
        copy_str(it->song_id, sizeof it->song_id, f[0]);
        copy_str(it->path, sizeof it->path, f[1]);
        if (nf > 2) copy_str(it->artist, sizeof it->artist, f[2]);
        if (nf > 3) copy_str(it->album, sizeof it->album, f[3]);
        if (nf > 4) copy_str(it->title, sizeof it->title, f[4]);
        if (nf > 5) it->duration_ms = parse_int(f[5], 0);
        if (nf > 6) copy_str(it->suffix, sizeof it->suffix, f[6]);
        if (nf > 7) copy_str(it->cover, sizeof it->cover, f[7]);
        g_dl_n++;
    }
    free(d);
}

static int dl_find_by_song(const char *song_id) {
    if (!song_id || !*song_id) return -1;
    for (int i = g_dl_n - 1; i >= 0; i--)
        if (!strcmp(g_dl[i].song_id, song_id)) return i;
    return -1;
}

static void dl_map_add_or_replace(const DlItem *it) {
    int idx = dl_find_by_song(it->song_id);
    if (idx >= 0) {
        g_dl[idx] = *it;
    } else if (g_dl_n < MAX_DL) {
        g_dl[g_dl_n++] = *it;
    } else {
        memmove(&g_dl[0], &g_dl[1], (size_t)(MAX_DL - 1) * sizeof g_dl[0]);
        g_dl[MAX_DL - 1] = *it;
    }
    dl_map_save();
}

static void dl_map_remove(int idx) {
    if (idx < 0 || idx >= g_dl_n) return;
    if (g_dl[idx].path[0]) {
        char dir[600];
        copy_str(dir, sizeof dir, g_dl[idx].path);
        char *sl = strrchr(dir, '/');
        if (sl) *sl = 0;
        unlink(g_dl[idx].path);
        /* prune empty album / artist folders left behind */
        while (sl && strncmp(dir, MUSIC_DIR "/", strlen(MUSIC_DIR) + 1) > 0) {
            if (rmdir(dir) != 0) break;
            sl = strrchr(dir, '/');
            if (sl) *sl = 0;
        }
    }
    memmove(&g_dl[idx], &g_dl[idx + 1], (size_t)(g_dl_n - idx - 1) * sizeof g_dl[0]);
    g_dl_n--;
    dl_map_save();
}

static void build_dest_path(const char *artist, const char *album, const char *title,
                            int track, const char *suffix, char *out, size_t outn) {
    char ar[96], al[96], ti[96], ext[12];
    sanitize_fname(artist && *artist ? artist : "Unknown Artist", ar, sizeof ar);
    sanitize_fname(album && *album ? album : "Unknown Album", al, sizeof al);
    sanitize_fname(title && *title ? title : "track", ti, sizeof ti);
    suffix_ext(suffix, ext, sizeof ext);
    if (track > 0)
        snprintf(out, outn, "%s/%s/%s/%02d - %s%s", MUSIC_DIR, ar, al, track, ti, ext);
    else
        snprintf(out, outn, "%s/%s/%s/%s%s", MUSIC_DIR, ar, al, ti, ext);
}

/* ------------------------------------------------------------------ */
/* download queue (one forked worker at a time)                       */
/* ------------------------------------------------------------------ */
static int dl_task_find_song(const char *song_id) {
    for (int i = 0; i < g_task_n; i++)
        if (g_tasks[i].state != 3 && !strcmp(g_tasks[i].it.song_id, song_id)) return i;
    return -1;
}

/* returns task idx, -1 invalid, -2 already saved, -3 already queued, -4 full */
static int dl_enqueue_item(const DlItem *it) {
    if (!it->song_id[0]) return -1;
    int di = dl_find_by_song(it->song_id);
    if (di >= 0 && file_exists(g_dl[di].path)) return -2;
    if (dl_task_find_song(it->song_id) >= 0) return -3;
    if (g_task_n >= MAX_TASKS) return -4;
    DlTask *t = &g_tasks[g_task_n];
    memset(t, 0, sizeof *t);
    t->it = *it;
    t->state = 0;
    g_task_n++;
    g_dl_rows_dirty = 1;
    return g_task_n - 1;
}

static int dl_enqueue_song(const Song *s) {
    if (!s || !s->id[0]) return -1;
    DlItem it;
    memset(&it, 0, sizeof it);
    copy_str(it.song_id, sizeof it.song_id, s->id);
    copy_str(it.artist, sizeof it.artist, s->artist);
    copy_str(it.album, sizeof it.album, s->album);
    copy_str(it.title, sizeof it.title, s->title[0] ? s->title : s->id);
    copy_str(it.suffix, sizeof it.suffix, s->suffix);
    copy_str(it.cover, sizeof it.cover, s->cover);
    it.duration_ms = s->duration_ms;
    build_dest_path(s->artist, s->album, it.title, s->track, s->suffix, it.path, sizeof it.path);
    return dl_enqueue_item(&it);
}

typedef struct { int fd; int last; } DlProg;

static int dl_prog_cb(void *ud, long long dltotal, long long dlnow, long long ultotal, long long ulnow) {
    (void)ultotal; (void)ulnow;
    DlProg *p = (DlProg *)ud;
    if (dltotal <= 0) return 0;
    int pct = (int)(dlnow * 100 / dltotal);
    if (pct > 99) pct = 99;
    if (pct != p->last) {
        p->last = pct;
        unsigned char b = (unsigned char)pct;
        ssize_t w = write(p->fd, &b, 1);
        (void)w;
    }
    return 0;
}

static void dl_kick(void) {
    if (g_dl_pid > 0) return;
    for (;;) {
        int idx = -1;
        for (int i = 0; i < g_task_n; i++)
            if (g_tasks[i].state == 0) { idx = i; break; }
        if (idx < 0) return;
        DlTask *t = &g_tasks[idx];
        char url[1100];
        if (api_song_url(t->it.song_id, t->it.suffix, url, sizeof url) != 0) {
            t->state = 3;
            g_dl_rows_dirty = 1;
            continue;  /* skip this task and try the next queued one */
        }
        char dir[600];
        copy_str(dir, sizeof dir, t->it.path);
        char *sl = strrchr(dir, '/');
        if (sl) { *sl = 0; mkdir_p(dir); }
        int pfd[2];
        if (pipe(pfd) != 0) { t->state = 3; continue; }
        pid_t p = fork();
        if (p < 0) { close(pfd[0]); close(pfd[1]); t->state = 3; continue; }
        if (p == 0) {
            close(pfd[0]);
            fcntl(pfd[1], F_SETFL, O_NONBLOCK);
            DlProg dp;
            dp.fd = pfd[1]; dp.last = -1;
            long long got = 0, total = 0;
            int code = 0;
            if (http_download(url, t->it.path, 900, dl_prog_cb, &dp, &got, &total, &code) != 0) {
                unlink(t->it.path);
                _exit(2);
            }
            _exit(0);
        }
        close(pfd[1]);
        fcntl(pfd[0], F_SETFL, O_NONBLOCK);
        g_dl_pid = p;
        g_dl_pipe = pfd[0];
        g_dl_cur = idx;
        t->state = 1;
        t->pct = 0;
        g_dl_rows_dirty = 1;
        if (cur_screen() == SCR_DOWNLOADS || cur_screen() == SCR_HOME) build_rows();
        g_dirty = 1;
        return;
    }
}

static void dl_cancel_task(int idx) {
    if (idx < 0 || idx >= g_task_n) return;
    DlTask *t = &g_tasks[idx];
    if (t->state == 0) {
        t->state = 3;
    } else if (t->state == 1 && idx == g_dl_cur && g_dl_pid > 0) {
        kill(g_dl_pid, SIGKILL);
        int st = 0;
        waitpid(g_dl_pid, &st, 0);
        if (g_dl_pipe >= 0) { close(g_dl_pipe); g_dl_pipe = -1; }
        g_dl_pid = -1;
        g_dl_cur = -1;
        char part[600];
        snprintf(part, sizeof part, "%s.part", t->it.path);
        unlink(part);
        t->state = 3;
    }
    g_dl_rows_dirty = 1;
}

static void dl_poll(void) {
    if (g_dl_pipe >= 0) {
        unsigned char buf[64];
        ssize_t n;
        int changed = 0;
        while ((n = read(g_dl_pipe, buf, sizeof buf)) > 0) {
            if (g_dl_cur >= 0 && g_dl_cur < g_task_n) {
                int np = buf[n - 1];
                if (np != g_tasks[g_dl_cur].pct) {
                    g_tasks[g_dl_cur].pct = np;
                    changed = 1;
                }
            }
        }
        if (changed) {
            g_dl_rows_dirty = 1;
            if (cur_screen() == SCR_DOWNLOADS) { build_rows(); g_dirty = 1; }
        }
    }
    if (g_dl_pid > 0) {
        int st = 0;
        pid_t w = waitpid(g_dl_pid, &st, WNOHANG);
        if (w == g_dl_pid) {
            if (g_dl_pipe >= 0) { close(g_dl_pipe); g_dl_pipe = -1; }
            int idx = g_dl_cur;
            g_dl_pid = -1;
            g_dl_cur = -1;
            if (idx >= 0 && idx < g_task_n) {
                DlTask *t = &g_tasks[idx];
                if (WIFEXITED(st) && WEXITSTATUS(st) == 0 && file_exists(t->it.path)) {
                    t->state = 2;
                    t->pct = 100;
                    dl_map_add_or_replace(&t->it);
                    char msg[120];
                    snprintf(msg, sizeof msg, "Saved: %.60s", t->it.title[0] ? t->it.title : t->it.song_id);
                    ui_toast(msg);
                } else {
                    t->state = 3;
                    ui_toast("Download failed");
                }
                g_dl_rows_dirty = 1;
                int scr = cur_screen();
                if (scr == SCR_DOWNLOADS || scr == SCR_HOME || scr == SCR_ALBUM || scr == SCR_PLAYLIST)
                    build_rows();
                g_dirty = 1;
            }
            dl_kick();
        }
    }
}

static void dl_abort_all(void) {
    if (g_dl_pid > 0) {
        kill(g_dl_pid, SIGKILL);
        int st = 0;
        waitpid(g_dl_pid, &st, 0);
        if (g_dl_cur >= 0 && g_dl_cur < g_task_n) {
            char part[600];
            snprintf(part, sizeof part, "%s.part", g_tasks[g_dl_cur].it.path);
            unlink(part);
        }
        g_dl_pid = -1;
    }
    if (g_dl_pipe >= 0) { close(g_dl_pipe); g_dl_pipe = -1; }
    g_dl_cur = -1;
}

/* ------------------------------------------------------------------ */
/* navigation                                                         */
/* ------------------------------------------------------------------ */
enum { EDIT_NONE = 0, EDIT_LOCAL, EDIT_GLOBAL, EDIT_USER, EDIT_PASS, EDIT_SEARCH };
static int g_edit_kind = EDIT_NONE;
static char g_edit_buf[192];
static void start_edit(int kind, const char *title, const char *initial, int masked);
static void finish_edit(int ok);

static NavEntry *cur(void) { return &g_nav[g_nav_n - 1]; }
static int cur_screen(void) { return g_nav[g_nav_n - 1].screen; }

static void reset_lists(void) {
    memset(&g_ls, 0, sizeof g_ls);
}

static void enter_screen(const NavEntry *e) {
    if (g_nav_n >= NAV_MAX) { ui_toast("Too deep"); return; }
    g_nav[g_nav_n++] = *e;
    reset_lists();
    g_need_load = 1;
    g_dirty = 1;
}

static void go_back(void) {
    if (g_nav_n > 1) {
        g_nav_n--;
        reset_lists();
        g_need_load = 1;
        g_dirty = 1;
    } else {
        g_quit = 1;
    }
}

static void push_home(void) {
    NavEntry e; memset(&e, 0, sizeof e);
    e.screen = SCR_HOME;
    copy_str(e.title, sizeof e.title, "Diskdrome");
    enter_screen(&e);
}
static void push_albumlist(const char *type, const char *title) {
    NavEntry e; memset(&e, 0, sizeof e);
    e.screen = SCR_ALBUMLIST;
    copy_str(e.list_type, sizeof e.list_type, type);
    copy_str(e.title, sizeof e.title, title);
    enter_screen(&e);
}
static void push_artists(void) {
    NavEntry e; memset(&e, 0, sizeof e);
    e.screen = SCR_ARTISTS; copy_str(e.title, sizeof e.title, "Artists");
    enter_screen(&e);
}
static void push_artist(const char *id, const char *name) {
    NavEntry e; memset(&e, 0, sizeof e);
    e.screen = SCR_ARTIST;
    copy_str(e.artist_id, sizeof e.artist_id, id);
    copy_str(e.title, sizeof e.title, name && *name ? name : "Artist");
    enter_screen(&e);
}
static void push_album(const char *id, const char *name, const char *artist, const char *artist_id) {
    NavEntry e; memset(&e, 0, sizeof e);
    e.screen = SCR_ALBUM;
    copy_str(e.album_id, sizeof e.album_id, id);
    copy_str(e.title, sizeof e.title, name && *name ? name : "Album");
    copy_str(e.album_artist, sizeof e.album_artist, artist ? artist : "");
    copy_str(e.album_artist_id, sizeof e.album_artist_id, artist_id ? artist_id : "");
    enter_screen(&e);
}
static void push_playlists(void) {
    NavEntry e; memset(&e, 0, sizeof e);
    e.screen = SCR_PLAYLISTS; copy_str(e.title, sizeof e.title, "Playlists");
    enter_screen(&e);
}
static void push_playlist(const char *id, const char *name) {
    NavEntry e; memset(&e, 0, sizeof e);
    e.screen = SCR_PLAYLIST;
    copy_str(e.playlist_id, sizeof e.playlist_id, id);
    copy_str(e.title, sizeof e.title, name && *name ? name : "Playlist");
    enter_screen(&e);
}
static void push_starred(void) {
    NavEntry e; memset(&e, 0, sizeof e);
    e.screen = SCR_STARRED; copy_str(e.title, sizeof e.title, "Starred");
    enter_screen(&e);
}
static void push_search(const char *q) {
    NavEntry e; memset(&e, 0, sizeof e);
    e.screen = SCR_SEARCH;
    copy_str(e.search_q, sizeof e.search_q, q);
    copy_str(e.title, sizeof e.title, "Search");
    enter_screen(&e);
}
static void push_downloads(void) {
    NavEntry e; memset(&e, 0, sizeof e);
    e.screen = SCR_DOWNLOADS; copy_str(e.title, sizeof e.title, "Downloads");
    enter_screen(&e);
}
static void push_settings(void) {
    NavEntry e; memset(&e, 0, sizeof e);
    e.screen = SCR_SETTINGS; copy_str(e.title, sizeof e.title, "Settings");
    enter_screen(&e);
}
static void push_themes(void) {
    NavEntry e; memset(&e, 0, sizeof e);
    e.screen = SCR_THEMES; copy_str(e.title, sizeof e.title, "Themes");
    enter_screen(&e);
}

/* ------------------------------------------------------------------ */
/* download actions                                                   */
/* ------------------------------------------------------------------ */
static void dl_report(int r, const char *title) {
    char msg[140];
    if (r == -2) ui_toast("Already saved on SD");
    else if (r == -3) ui_toast("Already queued");
    else if (r == -4) ui_toast("Download queue full");
    else if (r >= 0) { snprintf(msg, sizeof msg, "Queued: %.60s", title ? title : ""); ui_toast(msg); }
    else ui_toast("Cannot download");
}

static void dl_queue_songs(const Song *songs, int n, const char *name) {
    int added = 0, dup = 0;
    for (int i = 0; i < n; i++) {
        int r = dl_enqueue_song(&songs[i]);
        if (r >= 0) added++;
        else if (r == -2 || r == -3) dup++;
    }
    dl_kick();
    char msg[140];
    if (added > 0) { snprintf(msg, sizeof msg, "Queued %d tracks (%.50s)", added, name ? name : ""); ui_toast(msg); }
    else if (dup > 0) ui_toast("Already saved");
    else ui_toast("No tracks found");
    g_dl_rows_dirty = 1;
    g_dirty = 1;
}

static void dl_start_album(const char *album_id, const char *name) {
    if (!cfg_configured()) { ui_toast("Server not configured"); return; }
    wifi_ensure(8000);
    char msg[140];
    snprintf(msg, sizeof msg, "Album: %.70s", name ? name : "");
    draw_spinner_frame(msg);
    Album al; memset(&al, 0, sizeof al);
    copy_str(al.id, sizeof al.id, album_id);
    Results tmp; memset(&tmp, 0, sizeof tmp);
    if (api_album_songs(album_id, &al, &tmp) != 0) {
        ui_toast(api_last_error());
        results_free(&tmp);
        g_dirty = 1;
        return;
    }
    dl_queue_songs(tmp.songs, tmp.nsongs, name);
    results_free(&tmp);
}

static void dl_start_playlist(const char *pl_id, const char *name) {
    if (!cfg_configured()) { ui_toast("Server not configured"); return; }
    wifi_ensure(8000);
    char msg[140];
    snprintf(msg, sizeof msg, "Playlist: %.70s", name ? name : "");
    draw_spinner_frame(msg);
    Results tmp; memset(&tmp, 0, sizeof tmp);
    if (api_playlist_songs(pl_id, &tmp) != 0) {
        ui_toast(api_last_error());
        results_free(&tmp);
        g_dirty = 1;
        return;
    }
    dl_queue_songs(tmp.songs, tmp.nsongs, name);
    results_free(&tmp);
}

static void dl_start_artist(const char *artist_id, const char *name) {
    if (!cfg_configured()) { ui_toast("Server not configured"); return; }
    wifi_ensure(8000);
    char msg[140];
    snprintf(msg, sizeof msg, "Artist: %.70s", name ? name : "");
    draw_spinner_frame(msg);
    Results ar; memset(&ar, 0, sizeof ar);
    if (api_artist_albums(artist_id, &ar) != 0) {
        ui_toast(api_last_error());
        results_free(&ar);
        g_dirty = 1;
        return;
    }
    int added = 0, dup = 0;
    int albums = ar.nalbums;
    for (int i = 0; i < albums; i++) {
        snprintf(msg, sizeof msg, "Fetching %d/%d", i + 1, albums);
        draw_spinner_frame(msg);
        Album al; memset(&al, 0, sizeof al);
        copy_str(al.id, sizeof al.id, ar.albums[i].id);
        Results tmp; memset(&tmp, 0, sizeof tmp);
        if (api_album_songs(ar.albums[i].id, &al, &tmp) != 0) { results_free(&tmp); continue; }
        for (int k = 0; k < tmp.nsongs; k++) {
            int r = dl_enqueue_song(&tmp.songs[k]);
            if (r >= 0) added++;
            else if (r == -2 || r == -3) dup++;
        }
        results_free(&tmp);
        if (g_task_n >= MAX_TASKS) break;
    }
    results_free(&ar);
    dl_kick();
    if (added > 0) { snprintf(msg, sizeof msg, "Queued %d tracks (%.50s)", added, name ? name : ""); ui_toast(msg); }
    else if (dup > 0) ui_toast("Already saved");
    else ui_toast("No tracks found");
    g_dl_rows_dirty = 1;
    g_dirty = 1;
}

/* current album / artist / playlist screen shortcuts */
static void album_download_all(void) {
    NavEntry *e = cur();
    if (g_res.nsongs > 0) dl_queue_songs(g_res.songs, g_res.nsongs, e->title);
    else dl_start_album(e->album_id, e->title);
}

static void artist_download_all(void) {
    NavEntry *e = cur();
    dl_start_artist(e->artist_id, e->title);
}

/* song action sheet: Download track / go to Album / go to Artist */
static void sheet_close(void) {
    g_sheet_open = 0;
    ui_modal_close();
    g_dirty = 1;
}

static void sheet_open(const Song *s) {
    if (!s) return;
    g_sheet_song = *s;
    g_sheet_open = 1;
    ui_modal_open();
    g_dirty = 1;
}

static void sheet_choose(int action) {
    Song s = g_sheet_song;
    g_sheet_open = 0;
    ui_modal_close();
    if (action == 1) {
        int r = dl_enqueue_song(&s);
        dl_report(r, s.title);
        dl_kick();
    } else if (action == 2 && s.album_id[0]) {
        push_album(s.album_id, s.album[0] ? s.album : "Album", s.artist, s.artist_id);
    } else if (action == 3 && s.artist_id[0]) {
        push_artist(s.artist_id, s.artist);
    }
    g_dirty = 1;
}

static void sheet_touch(const TouchEv *ev) {
    if (ev->type != 0) return;
    if (ui_hit(84, 148, 192, 36, ev->x, ev->y)) { sheet_choose(1); return; }
    if (ui_hit(84, 192, 92, 34, ev->x, ev->y)) {
        if (g_sheet_song.album_id[0]) sheet_choose(2);
        return;
    }
    if (ui_hit(184, 192, 92, 34, ev->x, ev->y)) {
        if (g_sheet_song.artist_id[0]) sheet_choose(3);
        return;
    }
    if (ui_hit(84, 234, 192, 28, ev->x, ev->y)) { sheet_close(); return; }
    /* tap outside the card dismisses it */
    if (ev->x < 60 || ev->x > 300 || ev->y < 92 || ev->y > 276) sheet_close();
}

static void sheet_draw(void) {
    if (!g_sheet_open) return;
    const Song *s = &g_sheet_song;
    ui_scrim();
    gfx_round(60, 92, 240, 184, 18, pal.surface);
    gfx_round_outline(60, 92, 240, 184, 18, pal.border, 1);
    gfx_text_clip(76, 104, 208, s->title[0] ? s->title : s->id, 15, pal.text, 1, 1);
    char sub[300];
    if (s->artist[0] && s->album[0]) snprintf(sub, sizeof sub, "%s - %s", s->artist, s->album);
    else snprintf(sub, sizeof sub, "%s", s->artist[0] ? s->artist : s->album);
    gfx_text_clip(76, 125, 208, sub, 11, pal.text2, 0, 1);
    ui_button(84, 148, 192, 36, "Download track", 1, 1);
    ui_button(84, 192, 92, 34, "Album", 0, s->album_id[0] != 0);
    ui_button(184, 192, 92, 34, "Artist", 0, s->artist_id[0] != 0);
    ui_button(84, 234, 192, 28, "Cancel", 0, 1);
}

/* ------------------------------------------------------------------ */
/* settings & row actions                                             */
/* ------------------------------------------------------------------ */
static void test_connection(void) {
    if (!cfg_configured()) { ui_toast("Configure server first"); return; }
    draw_spinner_frame("Testing...");
    wifi_ensure(8000);
    long long t0 = now_ms();
    int rc = server_ping(4000, 6000);
    long long dt = now_ms() - t0;
    char msg[140];
    if (rc == 0) {
        snprintf(msg, sizeof msg, "Connected: %s (%lld ms)", server_is_local() ? "local" : "global", dt);
        ui_toast(msg);
        build_rows();
    } else {
        snprintf(msg, sizeof msg, "Failed: %.80s", api_last_error());
        ui_toast(msg);
    }
    g_dirty = 1;
}

static void settings_tap(int id) {
    switch (id) {
    case 0:
        cfg.server_mode = (cfg.server_mode + 1) % 3;
        config_save();
        server_invalidate();
        ui_toast(cfg.server_mode == 0 ? "Server: Auto (fastest)" : (cfg.server_mode == 1 ? "Server: Local only" : "Server: Global only"));
        build_rows();
        g_dirty = 1;
        break;
    case 1: start_edit(EDIT_LOCAL, "Local URL", cfg.local_url, 0); break;
    case 2: start_edit(EDIT_GLOBAL, "Global URL", cfg.global_url, 0); break;
    case 3: start_edit(EDIT_USER, "Username", cfg.user, 0); break;
    case 4: start_edit(EDIT_PASS, "Password", cfg.pass, 1); break;
    case 5: push_themes(); break;
    case 6:
        cleanup_legacy_cache();
        ui_toast("Old cache cleared");
        g_dirty = 1;
        break;
    case 7: test_connection(); break;
    case 8: g_quit = 1; break;
    default: break;
    }
}

static void row_tap(int idx) {
    if (idx < 0 || idx >= g_nrows) return;
    int scr = cur_screen();
    int id = g_rows[idx].id;
    NavEntry *e = cur();
    switch (scr) {
    case SCR_HOME:
        switch (id) {
        case H_RECENT_ADDED: push_albumlist("recentlyAdded", "Recently Added"); break;
        case H_RECENT_PLAYED: push_albumlist("recent", "Recently Played"); break;
        case H_FREQUENT: push_albumlist("frequent", "Most Played"); break;
        case H_ALBUMS: push_albumlist("alphabeticalByName", "Albums"); break;
        case H_ARTISTS: push_artists(); break;
        case H_PLAYLISTS: push_playlists(); break;
        case H_STARRED: push_starred(); break;
        case H_SEARCH: start_edit(EDIT_SEARCH, "Search", e->search_q, 0); break;
        case H_DOWNLOADS: push_downloads(); break;
        case H_SETTINGS: push_settings(); break;
        default: break;
        }
        break;
    case SCR_ALBUMLIST:
        if (id >= 0 && id < g_res.nalbums)
            push_album(g_res.albums[id].id, g_res.albums[id].name, g_res.albums[id].artist, g_res.albums[id].artist_id);
        break;
    case SCR_ARTIST:
        if (id == ROW_ARTIST_DLALL) {
            artist_download_all();
        } else if (id >= ROW_ALBUM_BASE) {
            int i = id - ROW_ALBUM_BASE;
            if (i >= 0 && i < g_res.nalbums) {
                const Album *a = &g_res.albums[i];
                const char *aid = a->artist_id[0] ? a->artist_id : e->artist_id;
                push_album(a->id, a->name, a->artist[0] ? a->artist : e->title, aid);
            }
        }
        break;
    case SCR_ARTISTS:
        if (id >= 0 && id < g_res.nartists)
            push_artist(g_res.artists[id].id, g_res.artists[id].name);
        break;
    case SCR_ALBUM:
        if (id == ROW_ALBUM_DL) {
            album_download_all();
        } else if (id == ROW_ALBUM_ARTIST) {
            if (e->album_artist_id[0]) push_artist(e->album_artist_id, e->album_artist);
            else ui_toast("Artist not available");
        } else if (id >= 0 && id < g_res.nsongs) {
            int r = dl_enqueue_song(&g_res.songs[id]);
            dl_report(r, g_res.songs[id].title);
            dl_kick();
            g_dirty = 1;
        }
        break;
    case SCR_PLAYLIST:
        if (id == ROW_PLAYLIST_DL) {
            if (g_res.nsongs > 0) dl_queue_songs(g_res.songs, g_res.nsongs, e->title);
        } else if (id >= 0 && id < g_res.nsongs) {
            sheet_open(&g_res.songs[id]);
        }
        break;
    case SCR_PLAYLISTS:
        if (id >= 0 && id < g_res.npls)
            push_playlist(g_res.pls[id].id, g_res.pls[id].name);
        break;
    case SCR_STARRED:
    case SCR_SEARCH:
        if (id >= ROW_ARTIST_BASE) {
            int i = id - ROW_ARTIST_BASE;
            if (i >= 0 && i < g_res.nartists) push_artist(g_res.artists[i].id, g_res.artists[i].name);
        } else if (id >= ROW_ALBUM_BASE) {
            int i = id - ROW_ALBUM_BASE;
            if (i >= 0 && i < g_res.nalbums)
                push_album(g_res.albums[i].id, g_res.albums[i].name, g_res.albums[i].artist, g_res.albums[i].artist_id);
        } else if (id >= 0 && id < g_res.nsongs) {
            sheet_open(&g_res.songs[id]);
        }
        break;
    case SCR_DOWNLOADS:
        if (id >= 0 && id < g_dl_n) {
            const DlItem *d = &g_dl[id];
            if (!file_exists(d->path)) { ui_toast("File missing"); break; }
            const char *p = d->path;
            if (!strncmp(p, MUSIC_DIR "/", strlen(MUSIC_DIR) + 1)) p += strlen(MUSIC_DIR) + 1;
            char msg[140];
            snprintf(msg, sizeof msg, "On SD: %.100s", p);
            ui_toast(msg);
            g_dirty = 1;
        }
        break;
    case SCR_SETTINGS: settings_tap(id); break;
    case SCR_THEMES:
        if (id >= 0 && id < theme_count()) {
            theme_save(id);
            build_rows();
            char msg[64];
            snprintf(msg, sizeof msg, "Theme: %s", theme_name(id));
            ui_toast(msg);
            g_dirty = 1;
        }
        break;
    default: break;
    }
}

static void row_long_press(int idx) {
    if (idx < 0 || idx >= g_nrows) return;
    int scr = cur_screen();
    int id = g_rows[idx].id;
    if (scr == SCR_ALBUMLIST) {
        if (id >= 0 && id < g_res.nalbums) dl_start_album(g_res.albums[id].id, g_res.albums[id].name);
    } else if (scr == SCR_ARTIST) {
        if (id == ROW_ARTIST_DLALL) {
            artist_download_all();
        } else if (id >= ROW_ALBUM_BASE) {
            int i = id - ROW_ALBUM_BASE;
            if (i >= 0 && i < g_res.nalbums) dl_start_album(g_res.albums[i].id, g_res.albums[i].name);
        }
    } else if (scr == SCR_ARTISTS) {
        if (id >= 0 && id < g_res.nartists) dl_start_artist(g_res.artists[id].id, g_res.artists[id].name);
    } else if (scr == SCR_ALBUM) {
        if (id == ROW_ALBUM_DL) {
            album_download_all();
        } else if (id >= 0 && id < g_res.nsongs) {
            int r = dl_enqueue_song(&g_res.songs[id]);
            dl_report(r, g_res.songs[id].title);
            dl_kick();
            g_dirty = 1;
        }
    } else if (scr == SCR_PLAYLIST) {
        if (id == ROW_PLAYLIST_DL) {
            if (g_res.nsongs > 0) dl_queue_songs(g_res.songs, g_res.nsongs, cur()->title);
        } else if (id >= 0 && id < g_res.nsongs) {
            int r = dl_enqueue_song(&g_res.songs[id]);
            dl_report(r, g_res.songs[id].title);
            dl_kick();
            g_dirty = 1;
        }
    } else if (scr == SCR_PLAYLISTS) {
        if (id >= 0 && id < g_res.npls) dl_start_playlist(g_res.pls[id].id, g_res.pls[id].name);
    } else if (scr == SCR_STARRED || scr == SCR_SEARCH) {
        if (id >= ROW_ARTIST_BASE) {
            int i = id - ROW_ARTIST_BASE;
            if (i >= 0 && i < g_res.nartists) dl_start_artist(g_res.artists[i].id, g_res.artists[i].name);
        } else if (id >= ROW_ALBUM_BASE) {
            int i = id - ROW_ALBUM_BASE;
            if (i >= 0 && i < g_res.nalbums) dl_start_album(g_res.albums[i].id, g_res.albums[i].name);
        } else if (id >= 0 && id < g_res.nsongs) {
            int r = dl_enqueue_song(&g_res.songs[id]);
            dl_report(r, g_res.songs[id].title);
            dl_kick();
            g_dirty = 1;
        }
    } else if (scr == SCR_DOWNLOADS) {
        if (id >= 0 && id < g_dl_n) {
            char t[80];
            copy_str(t, sizeof t, g_dl[id].title);
            dl_map_remove(id);
            char msg[140];
            snprintf(msg, sizeof msg, "Deleted: %.70s", t);
            ui_toast(msg);
            build_rows();
            g_dirty = 1;
        } else if (id < 0) {
            int ti = -id - 1;
            if (ti >= 0 && ti < g_task_n) {
                dl_cancel_task(ti);
                ui_toast("Download cancelled");
                build_rows();
                g_dirty = 1;
            }
        }
    }
}

/* ------------------------------------------------------------------ */
/* row building                                                       */
/* ------------------------------------------------------------------ */
static void row_set(int i, const char *title, const char *sub, const char *right, int id, uint32_t color) {
    if (i < 0 || i >= MAX_ROWS) return;
    ListRow *r = &g_rows[i];
    r->title = g_rtitle[i];
    r->sub = g_rsub[i];
    r->right = g_rright[i];
    copy_str(g_rtitle[i], sizeof g_rtitle[i], title ? title : "");
    if (sub && *sub) copy_str(g_rsub[i], sizeof g_rsub[i], sub);
    else g_rsub[i][0] = 0;
    if (right && *right) copy_str(g_rright[i], sizeof g_rright[i], right);
    else g_rright[i][0] = 0;
    r->id = id;
    r->color = color;
}

static int dl_song_saved(const char *song_id) {
    int di = dl_find_by_song(song_id);
    return di >= 0 && file_exists(g_dl[di].path);
}

static void build_rows(void) {
    int scr = cur_screen();
    int n = 0;
    char buf[256], rbuf[32];
    g_nrows = 0;
    switch (scr) {
    case SCR_HOME: {
        int act = 0;
        for (int i = 0; i < g_task_n; i++)
            if (g_tasks[i].state == 0 || g_tasks[i].state == 1) act++;
        row_set(n++, "Recently Added", "latest albums", NULL, H_RECENT_ADDED, 0);
        row_set(n++, "Recently Played", "albums you played", NULL, H_RECENT_PLAYED, 0);
        row_set(n++, "Most Played", "popular albums", NULL, H_FREQUENT, 0);
        row_set(n++, "Albums", "all albums A-Z", NULL, H_ALBUMS, 0);
        row_set(n++, "Artists", "browse by artist", NULL, H_ARTISTS, 0);
        row_set(n++, "Playlists", "server playlists", NULL, H_PLAYLISTS, 0);
        row_set(n++, "Starred", "favourites", NULL, H_STARRED, 0);
        row_set(n++, "Search", "songs, albums, artists", NULL, H_SEARCH, 0);
        if (act > 0) {
            snprintf(buf, sizeof buf, "downloading %d track%s...", act, act == 1 ? "" : "s");
            row_set(n++, "Downloads", buf, NULL, H_DOWNLOADS, pal.accent);
        } else {
            row_set(n++, "Downloads", "saved on SD card", NULL, H_DOWNLOADS, 0);
        }
        row_set(n++, "Settings", "server, themes, old cache", NULL, H_SETTINGS, 0);
        break;
    }
    case SCR_ALBUMLIST:
        for (int i = 0; i < g_res.nalbums && n < MAX_ROWS; i++) {
            const Album *a = &g_res.albums[i];
            if (a->year[0]) snprintf(rbuf, sizeof rbuf, "%s", a->year);
            else if (a->song_count > 0) snprintf(rbuf, sizeof rbuf, "%d", a->song_count);
            else rbuf[0] = 0;
            row_set(n++, a->name[0] ? a->name : "Unknown Album", a->artist, rbuf, i, 0);
        }
        break;
    case SCR_ARTIST:
        row_set(n++, "Download All Albums", "save every album of this artist", "DL", ROW_ARTIST_DLALL, pal.accent);
        for (int i = 0; i < g_res.nalbums && n < MAX_ROWS; i++) {
            const Album *a = &g_res.albums[i];
            if (a->year[0]) snprintf(rbuf, sizeof rbuf, "%s", a->year);
            else if (a->song_count > 0) snprintf(rbuf, sizeof rbuf, "%d", a->song_count);
            else rbuf[0] = 0;
            row_set(n++, a->name[0] ? a->name : "Unknown Album", a->artist, rbuf, ROW_ALBUM_BASE + i, 0);
        }
        break;
    case SCR_ARTISTS:
        for (int i = 0; i < g_res.nartists && n < MAX_ROWS; i++) {
            const Artist *a = &g_res.artists[i];
            snprintf(buf, sizeof buf, "%d album%s", a->albums, a->albums == 1 ? "" : "s");
            row_set(n++, a->name[0] ? a->name : "Unknown Artist", buf, NULL, i, 0);
        }
        break;
    case SCR_ALBUM: {
        const NavEntry *e = cur();
        int total = g_res.nsongs, saved = 0;
        for (int i = 0; i < total; i++) if (dl_song_saved(g_res.songs[i].id)) saved++;
        if (total > 0 && saved >= total) {
            snprintf(buf, sizeof buf, "all %d track%s on SD", total, total == 1 ? "" : "s");
            row_set(n++, "Download Album", buf, "OK", ROW_ALBUM_DL, pal.success);
        } else {
            if (saved > 0) snprintf(buf, sizeof buf, "%d of %d tracks on SD", saved, total);
            else snprintf(buf, sizeof buf, "save %d track%s to SD card", total, total == 1 ? "" : "s");
            row_set(n++, "Download Album", buf, "DL", ROW_ALBUM_DL, pal.accent);
        }
        if (e->album_artist[0] && e->album_artist_id[0])
            row_set(n++, e->album_artist, "Open artist page", ">", ROW_ALBUM_ARTIST, 0);
        for (int i = 0; i < total && n < MAX_ROWS; i++) {
            const Song *s = &g_res.songs[i];
            int sv = dl_song_saved(s->id);
            fmt_time_ms(s->duration_ms, rbuf, sizeof rbuf);
            row_set(n++, s->title[0] ? s->title : s->id,
                    sv ? "Saved on SD" : "tap to download",
                    s->duration_ms > 0 ? rbuf : NULL, i, sv ? pal.success : 0);
        }
        break;
    }
    case SCR_PLAYLIST: {
        int total = g_res.nsongs, saved = 0;
        for (int i = 0; i < total; i++) if (dl_song_saved(g_res.songs[i].id)) saved++;
        if (total > 0 && saved >= total) {
            snprintf(buf, sizeof buf, "all %d track%s on SD", total, total == 1 ? "" : "s");
            row_set(n++, "Download Playlist", buf, "OK", ROW_PLAYLIST_DL, pal.success);
        } else {
            snprintf(buf, sizeof buf, "save %d track%s to SD card", total, total == 1 ? "" : "s");
            row_set(n++, "Download Playlist", buf, "DL", ROW_PLAYLIST_DL, pal.accent);
        }
        for (int i = 0; i < total && n < MAX_ROWS; i++) {
            const Song *s = &g_res.songs[i];
            int sv = dl_song_saved(s->id);
            fmt_time_ms(s->duration_ms, rbuf, sizeof rbuf);
            row_set(n++, s->title[0] ? s->title : s->id, s->artist,
                    s->duration_ms > 0 ? rbuf : NULL, i, sv ? pal.success : 0);
        }
        break;
    }
    case SCR_PLAYLISTS:
        for (int i = 0; i < g_res.npls && n < MAX_ROWS; i++) {
            const Playlist *p = &g_res.pls[i];
            snprintf(buf, sizeof buf, "%d song%s", p->songs, p->songs == 1 ? "" : "s");
            row_set(n++, p->name[0] ? p->name : "Playlist", buf, NULL, i, 0);
        }
        break;
    case SCR_STARRED:
    case SCR_SEARCH:
        for (int i = 0; i < g_res.nsongs && n < MAX_ROWS; i++) {
            const Song *s = &g_res.songs[i];
            fmt_time_ms(s->duration_ms, rbuf, sizeof rbuf);
            row_set(n++, s->title[0] ? s->title : s->id, s->artist,
                    s->duration_ms > 0 ? rbuf : NULL, i, dl_song_saved(s->id) ? pal.success : 0);
        }
        for (int i = 0; i < g_res.nalbums && n < MAX_ROWS; i++) {
            const Album *a = &g_res.albums[i];
            row_set(n++, a->name[0] ? a->name : "Unknown Album", a->artist,
                    a->year[0] ? a->year : NULL, ROW_ALBUM_BASE + i, 0);
        }
        for (int i = 0; i < g_res.nartists && n < MAX_ROWS; i++) {
            const Artist *a = &g_res.artists[i];
            snprintf(buf, sizeof buf, "%d album%s", a->albums, a->albums == 1 ? "" : "s");
            row_set(n++, a->name[0] ? a->name : "Unknown Artist", buf, NULL, ROW_ARTIST_BASE + i, 0);
        }
        break;
    case SCR_DOWNLOADS:
        for (int i = 0; i < g_task_n && n < MAX_ROWS; i++) {
            const DlTask *t = &g_tasks[i];
            if (t->state != 0 && t->state != 1) continue;
            if (t->state == 1) snprintf(rbuf, sizeof rbuf, "%d%%", t->pct);
            else snprintf(rbuf, sizeof rbuf, "queued");
            row_set(n++, t->it.title[0] ? t->it.title : t->it.song_id,
                    t->state == 1 ? "Downloading..." : "Waiting...", rbuf, -(i + 1), pal.accent);
        }
        for (int i = g_dl_n - 1; i >= 0 && n < MAX_ROWS; i--) {
            const DlItem *d = &g_dl[i];
            if (d->artist[0] && d->album[0]) snprintf(buf, sizeof buf, "%s - %s", d->artist, d->album);
            else snprintf(buf, sizeof buf, "%s", d->artist[0] ? d->artist : d->album);
            fmt_time_ms(d->duration_ms, rbuf, sizeof rbuf);
            row_set(n++, d->title[0] ? d->title : d->song_id, buf,
                    d->duration_ms > 0 ? rbuf : NULL, i, pal.success);
        }
        break;
    case SCR_SETTINGS: {
        static const char *const modetags[] = { "AUTO", "LOCAL", "GLOBAL" };
        int sm = cfg.server_mode;
        if (sm < 0 || sm > 2) sm = 0;
        row_set(n++, "Server",
                sm == 0 ? "Auto - fastest of local/global" : (sm == 1 ? "Local URL only" : "Global URL only"),
                modetags[sm], 0, 0);
        row_set(n++, "Local URL", cfg.local_url[0] ? cfg.local_url : "not set", NULL, 1, 0);
        row_set(n++, "Global URL", cfg.global_url[0] ? cfg.global_url : "not set", NULL, 2, 0);
        row_set(n++, "Username", cfg.user[0] ? cfg.user : "not set", NULL, 3, 0);
        row_set(n++, "Password", cfg.pass[0] ? "saved (encrypted)" : "not set", NULL, 4, 0);
        row_set(n++, "Themes", theme_name(g_theme), NULL, 5, 0);
        row_set(n++, "Clear old cache", "delete old audio cache & queue", NULL, 6, 0);
        row_set(n++, "Test connection", cfg_configured() ? server_status_text() : "not configured", NULL, 7, 0);
        row_set(n++, "Exit", "return to stock player", NULL, 8, 0);
        break;
    }
    case SCR_THEMES:
        for (int i = 0; i < theme_count() && n < MAX_ROWS; i++)
            row_set(n++, theme_name(i), NULL, i == g_theme ? "active" : NULL, i, 0);
        break;
    default: break;
    }
    g_nrows = n;
    g_dl_rows_dirty = 0;
}

/* ------------------------------------------------------------------ */
/* screen loading (blocking; caller already drew the spinner frame)   */
/* ------------------------------------------------------------------ */
static void do_load(void) {
    NavEntry *e = cur();
    int scr = e->screen;
    g_load_err = 0;
    g_err_msg[0] = 0;
    results_free(&g_res);
    g_nrows = 0;
    if (scr == SCR_HOME || scr == SCR_SETTINGS || scr == SCR_THEMES || scr == SCR_DOWNLOADS) {
        build_rows();
        g_dirty = 1;
        return;
    }
    if (!cfg_configured()) {
        g_load_err = 1;
        copy_str(g_err_msg, sizeof g_err_msg, "Server not configured - open Settings");
        g_dirty = 1;
        return;
    }
    wifi_ensure(8000);
    int rc = -1;
    switch (scr) {
    case SCR_ALBUMLIST: rc = api_album_list(e->list_type, 100, 0, &g_res); break;
    case SCR_ARTISTS: rc = api_artists(&g_res); break;
    case SCR_ARTIST: rc = api_artist_albums(e->artist_id, &g_res); break;
    case SCR_ALBUM:
        memset(&g_album, 0, sizeof g_album);
        copy_str(g_album.id, sizeof g_album.id, e->album_id);
        copy_str(g_album.name, sizeof g_album.name, e->title);
        copy_str(g_album.artist, sizeof g_album.artist, e->album_artist);
        rc = api_album_songs(e->album_id, &g_album, &g_res);
        if (rc == 0) {
            if (g_album.name[0]) copy_str(e->title, sizeof e->title, g_album.name);
            if (!e->album_artist[0] && g_album.artist[0])
                copy_str(e->album_artist, sizeof e->album_artist, g_album.artist);
            if (!e->album_artist_id[0] && g_album.artist_id[0])
                copy_str(e->album_artist_id, sizeof e->album_artist_id, g_album.artist_id);
            if (!e->album_artist_id[0]) {
                for (int i = 0; i < g_res.nsongs; i++)
                    if (g_res.songs[i].artist_id[0]) {
                        copy_str(e->album_artist_id, sizeof e->album_artist_id, g_res.songs[i].artist_id);
                        break;
                    }
            }
            if (!e->album_artist[0]) {
                for (int i = 0; i < g_res.nsongs; i++)
                    if (g_res.songs[i].artist[0]) {
                        copy_str(e->album_artist, sizeof e->album_artist, g_res.songs[i].artist);
                        break;
                    }
            }
        }
        break;
    case SCR_PLAYLISTS: rc = api_playlists(&g_res); break;
    case SCR_PLAYLIST: rc = api_playlist_songs(e->playlist_id, &g_res); break;
    case SCR_STARRED: rc = api_starred(&g_res); break;
    case SCR_SEARCH: rc = api_search(e->search_q, &g_res); break;
    default: break;
    }
    if (rc != 0) {
        g_load_err = 1;
        copy_str(g_err_msg, sizeof g_err_msg, api_last_error());
    } else {
        build_rows();
    }
    g_dirty = 1;
}

/* ------------------------------------------------------------------ */
/* drawing                                                            */
/* ------------------------------------------------------------------ */
static void draw_spinner_frame(const char *title) {
    g_last_draw_ms = now_ms();
    ui_begin();
    if (g_nav_n > 0) {
        NavEntry *e = cur();
        ui_header(e->title, g_nav_n > 1);
    }
    ui_spinner(title);
    g_toast_was = 0;
    g_dirty = 0;
}

static void draw_list_screen(void) {
    NavEntry *e = cur();
    int scr = e->screen;
    ui_header(e->title, g_nav_n > 1);
    if (scr == SCR_HOME) ui_header_right("EXIT", 0);
    if (scr == SCR_ALBUM || scr == SCR_ARTIST) ui_header_right("DL", 1);
    if (g_load_err) {
        gfx_text_clip(70, 136, 220, "Could not load", 16, pal.text, 1, 1);
        gfx_text_clip(62, 162, 236, g_err_msg, 12, pal.text2, 0, 1);
        ui_button(120, 204, 120, 32, "Tap to retry", 0, 1);
        return;
    }
    if (g_nrows == 0) {
        const char *msg = "Nothing here";
        if (scr == SCR_DOWNLOADS) msg = "No downloads yet";
        gfx_text_clip(70, 160, 220, msg, 15, pal.text2, 1, 1);
        return;
    }
    int sel = (scr == SCR_THEMES) ? g_theme : -1;
    ui_list_draw(&g_ls, g_rows, g_nrows, LIST_X, LIST_Y, LIST_W, LIST_H, ROWH, sel);
}

static void draw(void) {
    g_last_draw_ms = now_ms();
    ui_begin();
    draw_list_screen();
    if (g_sheet_open) sheet_draw();
    ui_toast_draw();
    if (ui_text_edit_active()) ui_text_edit_draw();
    gfx_flush_force();
    g_dirty = 0;
    g_toast_was = ui_toast_active();
}

/* ------------------------------------------------------------------ */
/* text edit                                                          */
/* ------------------------------------------------------------------ */
static void trim_inplace(char *s) {
    char *p = s;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (p != s) memmove(s, p, strlen(p) + 1);
    size_t l = strlen(s);
    while (l > 0 && (s[l - 1] == ' ' || s[l - 1] == '\t' || s[l - 1] == '\r' || s[l - 1] == '\n')) s[--l] = 0;
}

static void start_edit(int kind, const char *title, const char *initial, int masked) {
    g_edit_kind = kind;
    copy_str(g_edit_buf, sizeof g_edit_buf, initial ? initial : "");
    ui_text_edit(title, g_edit_buf, sizeof g_edit_buf, masked);
}

static void finish_edit(int ok) {
    int kind = g_edit_kind;
    g_edit_kind = EDIT_NONE;
    g_dirty = 1;
    if (!ok || kind == EDIT_NONE) return;
    trim_inplace(g_edit_buf);
    if (kind == EDIT_LOCAL || kind == EDIT_GLOBAL) {
        if (g_edit_buf[0] && !is_http_url(g_edit_buf)) {
            ui_toast("URL must start with http:// or https://");
            return;
        }
        if (kind == EDIT_LOCAL) copy_str(cfg.local_url, sizeof cfg.local_url, g_edit_buf);
        else copy_str(cfg.global_url, sizeof cfg.global_url, g_edit_buf);
        config_save();
        server_invalidate();
        build_rows();
    } else if (kind == EDIT_USER) {
        copy_str(cfg.user, sizeof cfg.user, g_edit_buf);
        config_save();
        server_invalidate();
        build_rows();
    } else if (kind == EDIT_PASS) {
        copy_str(cfg.pass, sizeof cfg.pass, g_edit_buf);
        config_save();
        server_invalidate();
        build_rows();
    } else if (kind == EDIT_SEARCH) {
        if (g_edit_buf[0]) push_search(g_edit_buf);
    }
}

/* ------------------------------------------------------------------ */
/* touch & keys                                                       */
/* ------------------------------------------------------------------ */
static void handle_touch(const TouchEv *ev) {
    if (ui_text_edit_active()) {
        int r = ui_text_edit_touch(ev);
        if (r != 0) finish_edit(r == 1);
        return;
    }
    if (g_sheet_open) {
        sheet_touch(ev);
        return;
    }
    int scr = cur_screen();
    if (ev->type == 0) {
        if (g_nav_n > 1 && hit_circle(84, 42, 19, ev->x, ev->y)) { go_back(); return; }
        if (hit_circle(276, 42, 19, ev->x, ev->y)) {
            if (scr == SCR_HOME) { g_quit = 1; return; }
            if (scr == SCR_ALBUM) { album_download_all(); return; }
            if (scr == SCR_ARTIST) { artist_download_all(); return; }
        }
        if (g_load_err) {
            g_load_err = 0;
            g_need_load = 1;
            g_dirty = 1;
            return;
        }
    }
    int idx = ui_list_touch(&g_ls, ev, LIST_X, LIST_Y, LIST_W, LIST_H, ROWH, g_nrows);
    if (idx >= 0) row_tap(idx);
    g_dirty = 1;
}

static void handle_key(int key) {
    if (ui_text_edit_active()) {
        if (key == DISC_HW_KEY_POWER) {
            ui_text_edit_close();
            finish_edit(0);
            g_dirty = 1;
        }
        return;
    }
    if (g_sheet_open) {
        if (key == DISC_HW_KEY_POWER) sheet_close();
        return;
    }
    if (key == DISC_HW_KEY_POWER) {
        if (g_nav_n > 1) go_back();
        else g_quit = 1;
    }
}

static void kick_load_if_needed(void) {
    if (!g_need_load) return;
    g_need_load = 0;
    int scr = cur_screen();
    int net = (scr == SCR_ALBUMLIST || scr == SCR_ARTISTS || scr == SCR_ARTIST ||
               scr == SCR_ALBUM || scr == SCR_PLAYLISTS || scr == SCR_PLAYLIST ||
               scr == SCR_STARRED || scr == SCR_SEARCH);
    if (net) draw_spinner_frame("Loading...");
    do_load();
}

static int list_animating(void) {
    if (g_nav_n <= 0 || g_sheet_open) return 0;
    return g_ls.dragging || g_ls.vel != 0;
}

static void cleanup_children(void) {
    dl_abort_all();
}

int diskdrome_main(void) {
    signal(SIGTERM, on_sig);
    signal(SIGINT, on_sig);
    signal(SIGHUP, on_sig);
    signal(SIGPIPE, SIG_IGN);

    mkdir_p(APP_ROOT);
    migrate_legacy_settings();
    cleanup_legacy_cache();

    config_load();
    theme_load();
    if (gfx_init(NULL) != 0) {
        fprintf(stderr, "diskdrome: gfx_init failed\n");
        return 1;
    }
    input_init();
    dl_map_load();
    push_home();
    draw_spinner_frame("Starting...");
    wifi_kick();

    while (!g_quit) {
        TouchEv ev;
        while (input_poll_touch(&ev)) handle_touch(&ev);
        int key, val;
        while (input_poll_key(&key, &val)) if (val) handle_key(key);
        if (input_take_power_longpress()) g_quit = 1;

        dl_poll();
        if (g_need_load) kick_load_if_needed();

        if (!ui_text_edit_active() && !g_sheet_open) {
            if (g_ls.dragging && g_ls.press_idx >= 0 && !g_ls.moved && !g_ls.long_fired &&
                now_ms() - g_ls.press_ms > 550) {
                g_ls.long_fired = 1;
                row_long_press(g_ls.press_idx);
            }
            ui_list_tick(&g_ls, LIST_Y, LIST_H, ROWH, g_nrows);
        }

        long long now = now_ms();
        int fast = list_animating();
        int slow = ui_text_edit_active() || ui_toast_active() || g_toast_was;
        long long redraw_ms = ui_text_edit_busy() ? 16 : 120;
        if (g_dirty || fast || (slow && now - g_last_draw_ms >= redraw_ms)) draw();

        sleep_ms(16);
    }

    cleanup_children();
    input_shutdown();
    gfx_shutdown();
    return 0;
}
