/* jstream.c - incremental JSON parser (see jstream.h)
 * SPDX-License-Identifier: CC-BY-NC-SA-4.0
 */
#include "jstream.h"
#include <string.h>

enum {
    EX_VALUE = 0, EX_OBJ_FIRST, EX_OBJ_KEY, EX_OBJ_COLON, EX_OBJ_NEXT,
    EX_ARR_FIRST, EX_ARR_VAL, EX_ARR_NEXT, EX_DONE
};
enum { LEX_NONE = 0, LEX_STR, LEX_NUM, LEX_LIT };

static const char *const LITS[3] = { "true", "false", "null" };

void js_init(JsParser *p, JsEmit emit, void *ud) {
    memset(p, 0, sizeof *p);
    p->emit = emit;
    p->ud = ud;
    p->expect = EX_VALUE;
}

static int after_value(const JsParser *p) {
    if (p->depth <= 0) return EX_DONE;
    return p->stack[p->depth - 1] ? EX_ARR_NEXT : EX_OBJ_NEXT;
}

static int emit(JsParser *p, JsEvent ev) {
    p->ev = ev;
    if (p->emit) return p->emit(p->ud, p);
    return 0;
}

static void str_reset(JsParser *p) {
    p->slen = 0;
    p->total = 0;
    p->truncated = 0;
    p->str[0] = 0;
}

/* keep 4 bytes of headroom so a UTF-8 sequence is never cut in half */
static void str_putc(JsParser *p, unsigned char c) {
    p->total++;
    if (p->slen >= JS_STR_MAX - 5) { p->truncated = 1; return; }
    p->str[p->slen++] = (char)c;
}

static void str_put_utf8(JsParser *p, unsigned int cp) {
    if (cp < 0x80) {
        str_putc(p, (unsigned char)cp);
    } else if (cp < 0x800) {
        str_putc(p, (unsigned char)(0xC0 | (cp >> 6)));
        str_putc(p, (unsigned char)(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        str_putc(p, (unsigned char)(0xE0 | (cp >> 12)));
        str_putc(p, (unsigned char)(0x80 | ((cp >> 6) & 0x3F)));
        str_putc(p, (unsigned char)(0x80 | (cp & 0x3F)));
    } else {
        str_putc(p, (unsigned char)(0xF0 | (cp >> 18)));
        str_putc(p, (unsigned char)(0x80 | ((cp >> 12) & 0x3F)));
        str_putc(p, (unsigned char)(0x80 | ((cp >> 6) & 0x3F)));
        str_putc(p, (unsigned char)(0x80 | (cp & 0x3F)));
    }
}

static int hexv(unsigned char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int finish_string(JsParser *p) {
    p->str[p->slen] = 0;
    p->str_len = p->total;
    p->lex = LEX_NONE;
    if (p->is_key) {
        p->expect = EX_OBJ_COLON;
        return emit(p, JS_KEY);
    }
    p->expect = (unsigned char)after_value(p);
    return emit(p, JS_STRING);
}

static int finish_number(JsParser *p) {
    p->str[p->slen] = 0;
    p->str_len = p->total;
    p->lex = LEX_NONE;
    p->expect = (unsigned char)after_value(p);
    return emit(p, JS_NUMBER);
}

static int close_cont(JsParser *p, JsEvent ev) {
    int d = p->depth;
    if (d <= 0) { p->err = 1; return -1; }
    int r = emit(p, ev); /* event depth = depth of the container being closed */
    p->depth = d - 1;
    p->expect = (unsigned char)after_value(p);
    return r;
}

int js_feed(JsParser *p, const char *data, size_t len) {
    if (p->err) return -1;
    for (size_t i = 0; i < len; ) {
        unsigned char c = (unsigned char)data[i];
        if (p->lex == LEX_STR) {
            if (p->esc == 0) {
                if (c == '"') {
                    if (finish_string(p) > 0) return 1;
                } else if (c == '\\') {
                    p->esc = 1;
                } else {
                    str_putc(p, c);
                }
            } else if (p->esc == 1) {
                p->esc = 0;
                switch (c) {
                    case '"':  str_putc(p, '"'); break;
                    case '\\': str_putc(p, '\\'); break;
                    case '/':  str_putc(p, '/'); break;
                    case 'b':  str_putc(p, '\b'); break;
                    case 'f':  str_putc(p, '\f'); break;
                    case 'n':  str_putc(p, '\n'); break;
                    case 'r':  str_putc(p, '\r'); break;
                    case 't':  str_putc(p, '\t'); break;
                    case 'u':  p->esc = 2; p->hexcnt = 0; p->cp = 0; break;
                    default:   p->err = 1; return -1;
                }
            } else {
                int hv = hexv(c);
                if (hv < 0) { p->err = 1; return -1; }
                p->cp = (p->cp << 4) | (unsigned)hv;
                if (++p->hexcnt == 4) {
                    unsigned int cp = p->cp;
                    if (p->hi) {
                        if (cp >= 0xDC00 && cp <= 0xDFFF) {
                            cp = 0x10000u + ((p->hi - 0xD800u) << 10) + (cp - 0xDC00u);
                            p->hi = 0;
                        } else {
                            str_put_utf8(p, 0xFFFDu);
                            p->hi = 0;
                            if (cp >= 0xD800 && cp <= 0xDBFF) { p->hi = cp; cp = 0; }
                        }
                    } else if (cp >= 0xD800 && cp <= 0xDBFF) {
                        p->hi = cp;
                        cp = 0;
                    }
                    if (cp) str_put_utf8(p, cp);
                    p->esc = 0;
                }
            }
            i++;
            continue;
        }
        if (p->lex == LEX_NUM) {
            if ((c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.' || c == 'e' || c == 'E') {
                str_putc(p, c);
                i++;
                continue;
            }
            if (finish_number(p) > 0) return 1;
            /* delimiter: re-examine the same character in the new state */
            continue;
        }
        if (p->lex == LEX_LIT) {
            const char *lit = LITS[p->lit_kind];
            if (c != (unsigned char)lit[p->lit_pos]) { p->err = 1; return -1; }
            if (!lit[++p->lit_pos]) {
                JsEvent ev = p->lit_kind == 0 ? JS_TRUE : (p->lit_kind == 1 ? JS_FALSE : JS_NULL);
                p->lex = LEX_NONE;
                p->expect = (unsigned char)after_value(p);
                if (emit(p, ev) > 0) return 1;
            }
            i++;
            continue;
        }
        /* normal state */
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') { i++; continue; }
        switch (p->expect) {
        case EX_VALUE:
        case EX_ARR_VAL:
        case EX_ARR_FIRST:
            if (c == ']' && p->expect == EX_ARR_FIRST) {
                int r = close_cont(p, JS_ARR_END);
                if (r < 0) return -1;
                if (r > 0) return 1;
            } else if (c == '{' || c == '[') {
                if (p->depth >= JS_MAX_DEPTH) { p->err = 1; return -1; }
                int isarr = (c == '[');
                p->stack[p->depth++] = (unsigned char)isarr;
                p->expect = (unsigned char)(isarr ? EX_ARR_FIRST : EX_OBJ_FIRST);
                if (emit(p, isarr ? JS_ARR_START : JS_OBJ_START) > 0) return 1;
            } else if (c == '"') {
                p->lex = LEX_STR; p->esc = 0; p->is_key = 0; str_reset(p);
            } else if (c == '-' || (c >= '0' && c <= '9')) {
                p->lex = LEX_NUM; str_reset(p); str_putc(p, c);
            } else if (c == 't' || c == 'f' || c == 'n') {
                p->lex = LEX_LIT;
                p->lit_kind = c == 't' ? 0 : (c == 'f' ? 1 : 2);
                p->lit_pos = 1;
            } else {
                p->err = 1; return -1;
            }
            break;
        case EX_OBJ_FIRST:
            if (c == '}') {
                int r = close_cont(p, JS_OBJ_END);
                if (r < 0) return -1;
                if (r > 0) return 1;
            } else if (c == '"') {
                p->lex = LEX_STR; p->esc = 0; p->is_key = 1; str_reset(p);
            } else {
                p->err = 1; return -1;
            }
            break;
        case EX_OBJ_KEY:
            if (c == '"') {
                p->lex = LEX_STR; p->esc = 0; p->is_key = 1; str_reset(p);
            } else {
                p->err = 1; return -1;
            }
            break;
        case EX_OBJ_COLON:
            if (c != ':') { p->err = 1; return -1; }
            p->expect = EX_VALUE;
            break;
        case EX_OBJ_NEXT:
            if (c == ',') {
                p->expect = EX_OBJ_KEY;
            } else if (c == '}') {
                int r = close_cont(p, JS_OBJ_END);
                if (r < 0) return -1;
                if (r > 0) return 1;
            } else {
                p->err = 1; return -1;
            }
            break;
        case EX_ARR_NEXT:
            if (c == ',') {
                p->expect = EX_ARR_VAL;
            } else if (c == ']') {
                int r = close_cont(p, JS_ARR_END);
                if (r < 0) return -1;
                if (r > 0) return 1;
            } else {
                p->err = 1; return -1;
            }
            break;
        case EX_DONE:
        default:
            p->err = 1;
            return -1;
        }
        i++;
    }
    return 0;
}

int js_finish(JsParser *p) {
    if (p->err) return -1;
    if (p->lex == LEX_NUM) {
        if (finish_number(p) > 0) return 1;
    } else if (p->lex != LEX_NONE) {
        return -1;
    }
    if (p->depth != 0 || p->expect != EX_DONE) return -1;
    return 0;
}
