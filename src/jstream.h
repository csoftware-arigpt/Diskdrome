/* jstream.h - incremental (streaming) JSON parser for low-RAM devices
 *
 * Push parser: feed arbitrary byte chunks with js_feed(), get one callback per
 * token.  There is no token array and no full-document buffer, so memory use
 * is constant (the parser struct) regardless of response size, and parsing
 * can stop early (callback returns 1) once the caller has all it needs.
 *
 * SPDX-License-Identifier: CC-BY-NC-SA-4.0
 */
#ifndef JSTREAM_H
#define JSTREAM_H

#include <stddef.h>

typedef enum {
    JS_OBJ_START = 1, JS_OBJ_END,
    JS_ARR_START, JS_ARR_END,
    JS_KEY, JS_STRING, JS_NUMBER,
    JS_TRUE, JS_FALSE, JS_NULL
} JsEvent;

#define JS_STR_MAX   256
#define JS_MAX_DEPTH 24

typedef struct JsParser JsParser;
/* return 0 to continue, >0 to stop parsing (success), <0 to abort (error) */
typedef int (*JsEmit)(void *ud, const JsParser *p);

struct JsParser {
    JsEmit emit;
    void  *ud;
    /* current event */
    JsEvent ev;
    char    str[JS_STR_MAX];  /* decoded key / string / raw number text */
    int     str_len;          /* full decoded length (may exceed buffer) */
    unsigned char truncated;
    int     depth;            /* container depth of the event */
    /* internal state */
    unsigned char stack[JS_MAX_DEPTH]; /* 0 = object, 1 = array */
    unsigned char expect;
    unsigned char lex;
    unsigned char esc;
    unsigned char is_key;
    unsigned char lit_pos;
    unsigned char lit_kind;
    unsigned char hexcnt;
    int     slen;
    int     total;
    unsigned int cp;
    unsigned int hi;
    int     err;
};

void js_init(JsParser *p, JsEmit emit, void *ud);
/* returns 0 ok, 1 stopped by emit, -1 syntax error */
int  js_feed(JsParser *p, const char *data, size_t len);
/* returns 0 ok, 1 stopped by emit, -1 incomplete / syntax error */
int  js_finish(JsParser *p);

#endif
