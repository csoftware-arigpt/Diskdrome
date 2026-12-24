/* subsonic.c - Navidrome / Subsonic API client
 *
 * JSON is parsed incrementally straight from the HTTP stream (jstream.c):
 * no response buffer and no token array, memory use is O(kept records) and
 * parsing stops early once a result cap is reached.  In auto server mode the
 * local and global endpoints are pinged in parallel and the fastest one wins.
 *
 * SPDX-License-Identifier: CC-BY-NC-SA-4.0
 */
#include "app.h"
#include "jstream.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdarg.h>
#include <ctype.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <signal.h>
#include <poll.h>
#include <sys/wait.h>

#define MAX_SONGS     800
#define MAX_ALBUMS    500
#define MAX_ARTISTS   500
#define MAX_PLAYLISTS 300

static char g_err[160];
static char g_base[208];
static int  g_is_local = 0;
static int  g_resolved_ok = 0;
static long long g_retry_at = 0;
static int  g_last_code = 0;

static void set_err(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_err, sizeof g_err, fmt, ap);
    va_end(ap);
}

const char *api_last_error(void) { return g_err[0] ? g_err : "Unknown error"; }

/* ------------------------------------------------------------------ */
/* results                                                            */
/* ------------------------------------------------------------------ */
void results_free(Results *r) {
    if (!r) return;
    free(r->albums); free(r->songs); free(r->artists); free(r->pls);
    memset(r, 0, sizeof *r);
}

static Song *add_song(Results *r) {
    if (!r || r->nsongs >= MAX_SONGS) return NULL;
    Song *p = (Song *)realloc(r->songs, (size_t)(r->nsongs + 1) * sizeof *p);
    if (!p) return NULL;
    r->songs = p;
    p = &r->songs[r->nsongs++];
    memset(p, 0, sizeof *p);
    return p;
}

static Album *add_album(Results *r) {
    if (!r || r->nalbums >= MAX_ALBUMS) return NULL;
    Album *p = (Album *)realloc(r->albums, (size_t)(r->nalbums + 1) * sizeof *p);
    if (!p) return NULL;
    r->albums = p;
    p = &r->albums[r->nalbums++];
    memset(p, 0, sizeof *p);
    return p;
}

static Artist *add_artist(Results *r) {
    if (!r || r->nartists >= MAX_ARTISTS) return NULL;
    Artist *p = (Artist *)realloc(r->artists, (size_t)(r->nartists + 1) * sizeof *p);
    if (!p) return NULL;
    r->artists = p;
    p = &r->artists[r->nartists++];
    memset(p, 0, sizeof *p);
    return p;
}

static Playlist *add_playlist(Results *r) {
    if (!r || r->npls >= MAX_PLAYLISTS) return NULL;
    Playlist *p = (Playlist *)realloc(r->pls, (size_t)(r->npls + 1) * sizeof *p);
    if (!p) return NULL;
    r->pls = p;
    p = &r->pls[r->npls++];
    memset(p, 0, sizeof *p);
    return p;
}

/* ------------------------------------------------------------------ */
/* streaming JSON -> records                                          */
/* ------------------------------------------------------------------ */
enum {
    T_PING = 0, T_ALBUMLIST, T_ARTISTS, T_ARTIST, T_ALBUM,
    T_PLAYLISTS, T_PLAYLIST, T_STARRED, T_SEARCH, T_SCROBBLE
};
enum { K_NONE = 0, K_SONG, K_ALBUM, K_ARTIST, K_PLAYLIST };

#define HS_MAX (JS_MAX_DEPTH + 2)

typedef struct {
    JsParser js;
    int target;
    Results *out;
    Album *album_out;
    int stop;                  /* result cap reached: abort transfer */
    int bad;                   /* syntax error */
    char status[16];
    char errmsg[160];
    char mkey[HS_MAX][28];     /* last member key at object depth d */
    char ckey[HS_MAX][28];     /* key naming the container at depth d */
    unsigned char is_arr[HS_MAX];
    unsigned char rec_kind[HS_MAX];
    void *rec_ptr[HS_MAX];
} Handler;

static void fill_song(Song *s, const char *k, const JsParser *p) {
    if (!strcmp(k, "id")) copy_str(s->id, sizeof s->id, p->str);
    else if (!strcmp(k, "title")) copy_str(s->title, sizeof s->title, p->str);
    else if (!strcmp(k, "album")) copy_str(s->album, sizeof s->album, p->str);
    else if (!strcmp(k, "albumId")) copy_str(s->album_id, sizeof s->album_id, p->str);
    else if (!strcmp(k, "artist")) copy_str(s->artist, sizeof s->artist, p->str);
    else if (!strcmp(k, "artistId")) copy_str(s->artist_id, sizeof s->artist_id, p->str);
    else if (!strcmp(k, "suffix")) copy_str(s->suffix, sizeof s->suffix, p->str);
    else if (!strcmp(k, "coverArt") || !strcmp(k, "cover")) copy_str(s->cover, sizeof s->cover, p->str);
    else if (!strcmp(k, "duration")) {
        int v = parse_int(p->str, 0);
        s->duration_ms = v > 0 ? v * 1000 : 0;
    } else if (!strcmp(k, "track")) s->track = parse_int(p->str, 0);
}

static void fill_album(Album *a, const char *k, const JsParser *p) {
    if (!strcmp(k, "id")) copy_str(a->id, sizeof a->id, p->str);
    else if (!strcmp(k, "name")) copy_str(a->name, sizeof a->name, p->str);
    else if (!strcmp(k, "artist")) copy_str(a->artist, sizeof a->artist, p->str);
    else if (!strcmp(k, "artistId")) copy_str(a->artist_id, sizeof a->artist_id, p->str);
    else if (!strcmp(k, "coverArt") || !strcmp(k, "cover")) copy_str(a->cover, sizeof a->cover, p->str);
    else if (!strcmp(k, "year")) {
        int yr = parse_int(p->str, 0);
        if (yr > 0) snprintf(a->year, sizeof a->year, "%d", yr);
    } else if (!strcmp(k, "songCount")) a->song_count = parse_int(p->str, 0);
}

static void fill_artist(Artist *a, const char *k, const JsParser *p) {
    if (!strcmp(k, "id")) copy_str(a->id, sizeof a->id, p->str);
    else if (!strcmp(k, "name")) copy_str(a->name, sizeof a->name, p->str);
    else if (!strcmp(k, "albumCount")) a->albums = parse_int(p->str, 0);
}

static void fill_playlist(Playlist *pl, const char *k, const JsParser *p) {
    if (!strcmp(k, "id")) copy_str(pl->id, sizeof pl->id, p->str);
    else if (!strcmp(k, "name")) copy_str(pl->name, sizeof pl->name, p->str);
    else if (!strcmp(k, "songCount")) pl->songs = parse_int(p->str, 0);
}

static int on_event(void *ud, const JsParser *p) {
    Handler *h = (Handler *)ud;
    int d = p->depth;
    if (d < 0 || d >= HS_MAX) return 0;
    switch (p->ev) {
    case JS_OBJ_START: {
        h->is_arr[d] = 0;
        if (d <= 1) h->ckey[d][0] = 0;
        else if (h->is_arr[d - 1]) copy_str(h->ckey[d], sizeof h->ckey[d], h->ckey[d - 1]);
        else copy_str(h->ckey[d], sizeof h->ckey[d], h->mkey[d - 1]);
        h->rec_kind[d] = K_NONE;
        h->rec_ptr[d] = NULL;
        const char *ck = h->ckey[d];
        int in_arr = d > 1 && h->is_arr[d - 1];
        int kind = K_NONE;
        void *ptr = NULL;
        switch (h->target) {
        case T_ALBUMLIST:
            if (in_arr && !strcmp(ck, "album")) { ptr = add_album(h->out); kind = K_ALBUM; }
            break;
        case T_ARTISTS:
            if (in_arr && !strcmp(ck, "artist")) { ptr = add_artist(h->out); kind = K_ARTIST; }
            break;
        case T_ARTIST:
            if (in_arr && !strcmp(ck, "album")) { ptr = add_album(h->out); kind = K_ALBUM; }
            break;
        case T_ALBUM:
            if (!in_arr && !strcmp(ck, "album") && h->album_out) { ptr = h->album_out; kind = K_ALBUM; }
            else if (in_arr && !strcmp(ck, "song")) { ptr = add_song(h->out); kind = K_SONG; }
            break;
        case T_PLAYLISTS:
            if (in_arr && !strcmp(ck, "playlist")) { ptr = add_playlist(h->out); kind = K_PLAYLIST; }
            break;
        case T_PLAYLIST:
            if (in_arr && !strcmp(ck, "entry")) { ptr = add_song(h->out); kind = K_SONG; }
            break;
        case T_STARRED:
            if (in_arr && !strcmp(ck, "song")) { ptr = add_song(h->out); kind = K_SONG; }
            break;
        case T_SEARCH:
            if (in_arr) {
                if (!strcmp(ck, "song")) { ptr = add_song(h->out); kind = K_SONG; }
                else if (!strcmp(ck, "album")) { ptr = add_album(h->out); kind = K_ALBUM; }
                else if (!strcmp(ck, "artist")) { ptr = add_artist(h->out); kind = K_ARTIST; }
            }
            break;
        default:
            break;
        }
        if (kind != K_NONE) {
            if (!ptr) { h->stop = 1; return 1; }
            h->rec_kind[d] = (unsigned char)kind;
            h->rec_ptr[d] = ptr;
        }
        break;
    }
    case JS_ARR_START:
        h->is_arr[d] = 1;
        if (d <= 1) h->ckey[d][0] = 0;
        else if (h->is_arr[d - 1]) copy_str(h->ckey[d], sizeof h->ckey[d], h->ckey[d - 1]);
        else copy_str(h->ckey[d], sizeof h->ckey[d], h->mkey[d - 1]);
        break;
    case JS_OBJ_END:
    case JS_ARR_END:
        h->rec_kind[d] = K_NONE;
        h->rec_ptr[d] = NULL;
        break;
    case JS_KEY:
        copy_str(h->mkey[d], sizeof h->mkey[d], p->str);
        break;
    case JS_STRING:
    case JS_NUMBER:
    case JS_TRUE:
    case JS_FALSE:
    case JS_NULL: {
        if (h->is_arr[d]) break;
        const char *ck = h->ckey[d];
        const char *mk = h->mkey[d];
        if (d == 1 || !strcmp(ck, "subsonic-response")) {
            if (!strcmp(mk, "status")) copy_str(h->status, sizeof h->status, p->str);
            break;
        }
        if (!strcmp(ck, "error")) {
            if (!strcmp(mk, "message")) copy_str(h->errmsg, sizeof h->errmsg, p->str);
            break;
        }
        int k = h->rec_kind[d];
        if (k == K_NONE || !h->rec_ptr[d]) break;
        if (k == K_SONG) fill_song((Song *)h->rec_ptr[d], mk, p);
        else if (k == K_ALBUM) fill_album((Album *)h->rec_ptr[d], mk, p);
        else if (k == K_ARTIST) fill_artist((Artist *)h->rec_ptr[d], mk, p);
        else if (k == K_PLAYLIST) fill_playlist((Playlist *)h->rec_ptr[d], mk, p);
        break;
    }
    default:
        break;
    }
    return 0;
}

static int on_chunk(void *ud, const char *data, size_t len) {
    Handler *h = (Handler *)ud;
    int r = js_feed(&h->js, data, len);
    if (r < 0) { h->bad = 1; return -1; }
    if (r > 0) return 1;
    return 0;
}

/* ------------------------------------------------------------------ */
/* URL + HTTP                                                         */
/* ------------------------------------------------------------------ */
static void normalize_url(const char *in, char *out, size_t outn) {
    copy_str(out, outn, in ? in : "");
    size_t l = strlen(out);
    while (l > 0 && (out[l - 1] == '/' || out[l - 1] == ' ')) out[--l] = 0;
    if (!strncasecmp(out, "http://", 7) || !strncasecmp(out, "https://", 8)) return;
    if (out[0]) {
        char tmp[220];
        snprintf(tmp, sizeof tmp, "http://%s", out);
        copy_str(out, outn, tmp);
    }
}

static int api_build_url(const char *base, const char *endpoint, const char *params,
                         int with_json, char *out, size_t outn) {
    char tok[40], user[160], src[320];
    const char *salt = "ndsc1";
    snprintf(src, sizeof src, "%s%s", cfg.pass, salt);
    md5_hex(src, tok);
    url_encode(cfg.user, user, sizeof user);
    int n;
    if (params && *params)
        n = snprintf(out, outn, "%s/rest/%s.view?%s&u=%s&t=%s&s=%s&v=1.16.1&c=Diskdrome%s",
                     base, endpoint, params, user, tok, salt, with_json ? "&f=json" : "");
    else
        n = snprintf(out, outn, "%s/rest/%s.view?u=%s&t=%s&s=%s&v=1.16.1&c=Diskdrome%s",
                     base, endpoint, user, tok, salt, with_json ? "&f=json" : "");
    return (n > 0 && n < (int)outn) ? 0 : -1;
}

/* Streams the response into the handler.  out/album_out may be NULL. */
static int api_stream_base(const char *base, int target, const char *endpoint, const char *params,
                           int connect_s, int total_s, Results *out, Album *album_out) {
    g_last_code = 0;
    char url[900];
    if (api_build_url(base, endpoint, params, 1, url, sizeof url) != 0) {
        set_err("Bad server URL");
        return -1;
    }
    Handler *h = (Handler *)calloc(1, sizeof *h);
    if (!h) { set_err("Out of memory"); return -1; }
    h->target = target;
    h->out = out;
    h->album_out = album_out;
    js_init(&h->js, on_event, h);
    int code = 0;
    int rc = http_get_stream(url, total_s, connect_s, on_chunk, h, &code);
    int bad = h->bad, stop = h->stop;
    char err[160];
    copy_str(err, sizeof err, h->errmsg);
    if (!bad && !stop && rc == 0) {
        int fr = js_finish(&h->js);
        if (fr < 0) bad = 1;
    }
    int ok_status = (h->status[0] && strcmp(h->status, "ok") == 0);
    free(h);
    g_last_code = code;
    if (bad) { set_err("Invalid JSON response"); return -1; }
    if (rc != 0) {
        if (code == 401 || code == 403) set_err("Access denied (HTTP %d)", code);
        else if (code > 0) set_err("Server error (HTTP %d)", code);
        else set_err("Server unreachable");
        return -1;
    }
    if (!ok_status) {
        if (err[0]) set_err("%s", err);
        else set_err("Server returned an error");
        return -1;
    }
    return 0;
}

static int ensure_base(void);
static int resolve_base(void);

static void results_clear(Results *r) {
    if (!r) return;
    r->nalbums = r->nsongs = r->nartists = r->npls = 0;
}

static int api_stream(int target, const char *endpoint, const char *params,
                      int connect_s, int total_s, Results *out, Album *album_out) {
    if (ensure_base() != 0) return -1;
    int rc = api_stream_base(g_base, target, endpoint, params, connect_s, total_s, out, album_out);
    if (rc != 0 && g_last_code == 0 && g_resolved_ok) {
        /* endpoint dropped (e.g. left home): re-race local/global once */
        server_invalidate();
        results_clear(out);
        if (resolve_base() == 0)
            rc = api_stream_base(g_base, target, endpoint, params, connect_s, total_s, out, album_out);
    }
    return rc;
}

/* ------------------------------------------------------------------ */
/* server selection (local / global / auto)                           */
/* ------------------------------------------------------------------ */
static int ping_base(const char *base, int connect_s, int total_s) {
    Results tmp;
    memset(&tmp, 0, sizeof tmp);
    int rc = api_stream_base(base, T_PING, "ping", "", connect_s, total_s, &tmp, NULL);
    results_free(&tmp);
    return rc == 0 ? 0 : -1;
}

typedef struct {
    int fd;
    pid_t pid;
} Probe;

/* race both candidates in parallel; first one to answer ping wins */
static int resolve_base(void) {
    long long now = now_ms();
    if (g_base[0] && now < g_retry_at) return g_resolved_ok ? 0 : -1;
    char loc[208] = "", glob[208] = "";
    normalize_url(cfg.local_url, loc, sizeof loc);
    normalize_url(cfg.global_url, glob, sizeof glob);
    const char *cand[2];
    int isloc[2];
    int n = 0;
    if (cfg.server_mode == 1) {
        if (loc[0]) { cand[n] = loc; isloc[n++] = 1; }
    } else if (cfg.server_mode == 2) {
        if (glob[0]) { cand[n] = glob; isloc[n++] = 0; }
    } else {
        if (loc[0]) { cand[n] = loc; isloc[n++] = 1; }
        if (glob[0]) { cand[n] = glob; isloc[n++] = 0; }
    }
    if (n == 0) {
        g_base[0] = 0; g_is_local = 0; g_resolved_ok = 0; g_retry_at = now + 3000;
        return -1;
    }
    if (n == 1) {
        int ok = ping_base(cand[0], 3, 5) == 0;
        copy_str(g_base, sizeof g_base, cand[0]);
        g_is_local = isloc[0];
        g_resolved_ok = ok;
        g_retry_at = now + (ok ? 45000 : 3000);
        return ok ? 0 : -1;
    }

    Probe pr[2];
    int forked = 0;
    for (int i = 0; i < 2; i++) {
        pr[i].fd = -1;
        pr[i].pid = -1;
        int fds[2];
        if (pipe(fds) != 0) continue;
        pid_t p = fork();
        if (p < 0) { close(fds[0]); close(fds[1]); continue; }
        if (p == 0) {
            close(fds[0]);
            char b = ping_base(cand[i], 3, 4) == 0 ? 1 : 0;
            ssize_t wr = write(fds[1], &b, 1);
            (void)wr;
            close(fds[1]);
            _exit(0);
        }
        close(fds[1]);
        pr[i].fd = fds[0];
        pr[i].pid = p;
        forked++;
    }
    if (forked == 0) {
        /* could not fork: sequential fallback */
        for (int i = 0; i < 2; i++) {
            if (ping_base(cand[i], i == 0 ? 2 : 4, i == 0 ? 4 : 8) == 0) {
                copy_str(g_base, sizeof g_base, cand[i]);
                g_is_local = isloc[i];
                g_resolved_ok = 1;
                g_retry_at = now + 45000;
                return 0;
            }
        }
        copy_str(g_base, sizeof g_base, cand[0]);
        g_is_local = isloc[0];
        g_resolved_ok = 0;
        g_retry_at = now + 3000;
        return -1;
    }

    int winner = -1;
    long long deadline = now_ms() + 4500;
    while (winner < 0) {
        struct pollfd pf[2];
        int idx[2];
        int np = 0;
        for (int i = 0; i < 2; i++) {
            if (pr[i].fd < 0) continue;
            pf[np].fd = pr[i].fd;
            pf[np].events = POLLIN;
            pf[np].revents = 0;
            idx[np] = i;
            np++;
        }
        if (np == 0) break;
        long long left = deadline - now_ms();
        if (left <= 0) break;
        int r = poll(pf, (nfds_t)np, (int)left);
        if (r < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (r == 0) break;
        for (int k = 0; k < np; k++) {
            if (!(pf[k].revents & (POLLIN | POLLHUP | POLLERR))) continue;
            int i = idx[k];
            char b = 0;
            ssize_t rd = read(pr[i].fd, &b, 1);
            close(pr[i].fd);
            pr[i].fd = -1;
            if (rd == 1 && b == 1) { winner = i; break; }
        }
    }
    /* stop the loser and reap both probe children */
    for (int i = 0; i < 2; i++) {
        if (pr[i].fd >= 0) { close(pr[i].fd); pr[i].fd = -1; }
        if (pr[i].pid > 0) {
            if (i != winner) kill(pr[i].pid, SIGKILL);
            int st = 0;
            waitpid(pr[i].pid, &st, 0);
            pr[i].pid = -1;
        }
    }
    if (winner >= 0) {
        copy_str(g_base, sizeof g_base, cand[winner]);
        g_is_local = isloc[winner];
        g_resolved_ok = 1;
    } else {
        copy_str(g_base, sizeof g_base, cand[0]);
        g_is_local = isloc[0];
        g_resolved_ok = 0;
    }
    g_retry_at = now + (winner >= 0 ? 45000 : 3000);
    return winner >= 0 ? 0 : -1;
}

void server_invalidate(void) { g_retry_at = 0; }

const char *server_base(void) {
    resolve_base();
    return g_base;
}

int server_is_local(void) { return g_is_local; }

const char *server_status_text(void) {
    if (!g_base[0] || !g_resolved_ok) return "not set";
    return g_is_local ? "local" : "global";
}

int server_ping(int connect_timeout_ms, int total_ms) {
    (void)connect_timeout_ms; (void)total_ms;
    server_invalidate();
    g_err[0] = 0;
    int r = resolve_base();
    if (r != 0) {
        if (!g_err[0]) set_err("Server unreachable");
        return -1;
    }
    return 0;
}

static int ensure_base(void) {
    if (!cfg.user[0] || (!cfg.local_url[0] && !cfg.global_url[0])) {
        set_err("Server is not configured");
        return -1;
    }
    if (resolve_base() != 0) {
        if (!g_err[0]) set_err("Server unreachable");
        return -1;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* API calls                                                          */
/* ------------------------------------------------------------------ */
int api_album_list(const char *type, int size, int offset, Results *out) {
    if (!out) return -1;
    char params[160];
    snprintf(params, sizeof params, "type=%s&size=%d&offset=%d", type ? type : "recentlyAdded", size, offset);
    return api_stream(T_ALBUMLIST, "getAlbumList2", params, 4, 15, out, NULL);
}

int api_artists(Results *out) {
    if (!out) return -1;
    return api_stream(T_ARTISTS, "getArtists", "", 4, 15, out, NULL);
}

int api_artist_albums(const char *id, Results *out) {
    if (!out || !id || !*id) return -1;
    char enc[200], params[260];
    url_encode(id, enc, sizeof enc);
    snprintf(params, sizeof params, "id=%s", enc);
    return api_stream(T_ARTIST, "getArtist", params, 4, 15, out, NULL);
}

int api_album_songs(const char *id, Album *al, Results *out) {
    if (!out || !id || !*id) return -1;
    char enc[200], params[260];
    url_encode(id, enc, sizeof enc);
    snprintf(params, sizeof params, "id=%s", enc);
    char keep_id[64];
    keep_id[0] = 0;
    if (al) copy_str(keep_id, sizeof keep_id, al->id);
    int rc = api_stream(T_ALBUM, "getAlbum", params, 4, 15, out, al);
    if (al && !al->id[0]) copy_str(al->id, sizeof al->id, keep_id);
    return rc;
}

int api_playlists(Results *out) {
    if (!out) return -1;
    return api_stream(T_PLAYLISTS, "getPlaylists", "", 4, 15, out, NULL);
}

int api_playlist_songs(const char *id, Results *out) {
    if (!out || !id || !*id) return -1;
    char enc[200], params[260];
    url_encode(id, enc, sizeof enc);
    snprintf(params, sizeof params, "id=%s", enc);
    return api_stream(T_PLAYLIST, "getPlaylist", params, 4, 20, out, NULL);
}

int api_starred(Results *out) {
    if (!out) return -1;
    return api_stream(T_STARRED, "getStarred2", "", 4, 15, out, NULL);
}

int api_search(const char *query, Results *out) {
    if (!out || !query) return -1;
    char q[420], params[560];
    url_encode(query, q, sizeof q);
    snprintf(params, sizeof params, "query=%s&songCount=40&albumCount=20&artistCount=20", q);
    return api_stream(T_SEARCH, "search3", params, 4, 15, out, NULL);
}

int api_scrobble(const char *id, int submission, long long when_ms) {
    if (!id || !*id) return -1;
    char enc[200], params[300];
    url_encode(id, enc, sizeof enc);
    if (submission && when_ms > 0)
        snprintf(params, sizeof params, "id=%s&submission=true&time=%lld", enc, when_ms);
    else
        snprintf(params, sizeof params, "id=%s&submission=%s", enc, submission ? "true" : "false");
    Results tmp;
    memset(&tmp, 0, sizeof tmp);
    int rc = api_stream(T_SCROBBLE, "scrobble", params, 4, 10, &tmp, NULL);
    results_free(&tmp);
    return rc;
}

int api_song_url(const char *id, const char *suffix, char *out, size_t outn) {
    (void)suffix;
    if (!id || !*id) return -1;
    if (ensure_base() != 0) return -1;
    char enc[200], params[260];
    url_encode(id, enc, sizeof enc);
    snprintf(params, sizeof params, "id=%s&format=raw", enc);
    return api_build_url(g_base, "stream", params, 0, out, outn);
}

static void cover_key(const char *cover_id, char *out, size_t outn) {
    size_t o = 0;
    for (const char *p = cover_id; *p && o + 1 < outn; p++) {
        unsigned char c = (unsigned char)*p;
        out[o++] = (isalnum(c) || c == '-' || c == '_') ? (char)c : '_';
    }
    out[o] = 0;
    if (!out[0]) snprintf(out, outn, "none");
}

/* downloads the cover straight to the SD cache file (no RAM buffer) */
int api_cover_fetch(const char *cover_id, char *out, size_t outn) {
    if (!cover_id || !*cover_id) return -1;
    mkdir_p(COVER_CACHE);
    char key[96], path[512];
    cover_key(cover_id, key, sizeof key);
    snprintf(path, sizeof path, "%s/%s.img", COVER_CACHE, key);
    if (file_exists(path) && file_size(path) > 100) {
        copy_str(out, outn, path);
        return 0;
    }
    if (ensure_base() != 0) return -1;
    char enc[300], params[400], url[1100];
    url_encode(cover_id, enc, sizeof enc);
    snprintf(params, sizeof params, "id=%s&size=300", enc);
    if (api_build_url(g_base, "getCoverArt", params, 0, url, sizeof url) != 0) return -1;
    long long got = 0, total = 0;
    int code = 0;
    if (http_download(url, path, 10, NULL, NULL, &got, &total, &code) == 0 && file_size(path) > 100) {
        copy_str(out, outn, path);
        return 0;
    }
    if (file_size(path) > 0) unlink(path);
    return -1;
}
