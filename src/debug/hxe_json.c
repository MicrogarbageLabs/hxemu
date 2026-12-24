/* hxe_json.c -- RFC 8259, recursively, with a depth limit. */
#include "hxe_json.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { const char *p, *end; int depth; } parser;

static void ws(parser *ps) {
    while (ps->p < ps->end && (*ps->p == ' ' || *ps->p == '\t' || *ps->p == '\n' || *ps->p == '\r')) ps->p++;
}

static int value(parser *ps, hxe_json *out);

static int hex4(const char *p) {
    int v = 0;
    for (int i = 0; i < 4; i++) {
        char c = p[i];
        v <<= 4;
        if (c >= '0' && c <= '9') v |= c - '0';
        else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
        else return -1;
    }
    return v;
}

static void put_utf8(char *o, size_t *n, unsigned cp) {
    if (cp < 0x80) o[(*n)++] = (char)cp;
    else if (cp < 0x800) { o[(*n)++] = (char)(0xC0 | cp >> 6); o[(*n)++] = (char)(0x80 | (cp & 0x3F)); }
    else if (cp < 0x10000) { o[(*n)++] = (char)(0xE0 | cp >> 12); o[(*n)++] = (char)(0x80 | ((cp >> 6) & 0x3F));
                             o[(*n)++] = (char)(0x80 | (cp & 0x3F)); }
    else { o[(*n)++] = (char)(0xF0 | cp >> 18); o[(*n)++] = (char)(0x80 | ((cp >> 12) & 0x3F));
           o[(*n)++] = (char)(0x80 | ((cp >> 6) & 0x3F)); o[(*n)++] = (char)(0x80 | (cp & 0x3F)); }
}

static char *string(parser *ps) {
    if (ps->p >= ps->end || *ps->p != '"') return NULL;
    ps->p++;
    const char *start = ps->p;
    while (ps->p < ps->end && *ps->p != '"') { if (*ps->p == '\\') ps->p++; ps->p++; }
    if (ps->p >= ps->end) return NULL;
    size_t len = (size_t)(ps->p - start);
    ps->p++;
    char *o = malloc(len + 1);
    if (!o) return NULL;
    size_t n = 0;
    for (const char *q = start; q < start + len; q++) {
        if (*q != '\\') { o[n++] = *q; continue; }
        q++;
        switch (*q) {
        case 'n': o[n++] = '\n'; break;
        case 't': o[n++] = '\t'; break;
        case 'r': o[n++] = '\r'; break;
        case 'b': o[n++] = '\b'; break;
        case 'f': o[n++] = '\f'; break;
        case 'u': {
            if (q + 4 >= start + len) { free(o); return NULL; }
            int cp = hex4(q + 1);
            if (cp < 0) { free(o); return NULL; }
            q += 4;
            if (cp >= 0xD800 && cp < 0xDC00 && q + 6 < start + len && q[1] == '\\' && q[2] == 'u') {
                int lo = hex4(q + 3);
                if (lo >= 0xDC00 && lo < 0xE000) { cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00); q += 6; }
            }
            put_utf8(o, &n, (unsigned)cp);       /* at most 4 bytes for the 6 or 12 read */
            break;
        }
        default: o[n++] = *q; break;             /* \" \\ \/ */
        }
    }
    o[n] = 0;
    return o;
}

static int push(hxe_json *arr, hxe_json *v, char *key) {
    hxe_json *k = realloc(arr->kids, sizeof *k * (size_t)(arr->n + 1));
    if (!k) return -1;
    arr->kids = k;
    if (arr->type == HXE_J_OBJ) {
        char **ks = realloc(arr->keys, sizeof *ks * (size_t)(arr->n + 1));
        if (!ks) return -1;
        arr->keys = ks;
        arr->keys[arr->n] = key;
    }
    arr->kids[arr->n++] = *v;
    return 0;
}

static int value(parser *ps, hxe_json *out) {
    memset(out, 0, sizeof *out);
    ws(ps);
    if (ps->p >= ps->end || ++ps->depth > 64) return -1;
    int r = 0;
    char c = *ps->p;
    if (c == '{' || c == '[') {
        out->type = c == '{' ? HXE_J_OBJ : HXE_J_ARR;
        ps->p++;
        ws(ps);
        if (ps->p < ps->end && *ps->p == (c == '{' ? '}' : ']')) { ps->p++; ps->depth--; return 0; }
        for (;;) {
            char *key = NULL;
            if (out->type == HXE_J_OBJ) {
                ws(ps);
                key = string(ps);
                ws(ps);
                if (!key || ps->p >= ps->end || *ps->p != ':') { free(key); r = -1; break; }
                ps->p++;
            }
            hxe_json v;
            if (value(ps, &v) || push(out, &v, key)) { hxe_json_free(&v); free(key); r = -1; break; }
            ws(ps);
            if (ps->p < ps->end && *ps->p == ',') { ps->p++; continue; }
            if (ps->p < ps->end && *ps->p == (c == '{' ? '}' : ']')) { ps->p++; break; }
            r = -1;
            break;
        }
    } else if (c == '"') {
        out->type = HXE_J_STR;
        out->str = string(ps);
        if (!out->str) r = -1;
    } else if (!strncmp(ps->p, "true", 4) && ps->end - ps->p >= 4) { out->type = HXE_J_BOOL; out->b = true; ps->p += 4; }
    else if (!strncmp(ps->p, "false", 5) && ps->end - ps->p >= 5) { out->type = HXE_J_BOOL; ps->p += 5; }
    else if (!strncmp(ps->p, "null", 4) && ps->end - ps->p >= 4) { out->type = HXE_J_NULL; ps->p += 4; }
    else if (c == '-' || (c >= '0' && c <= '9')) {
        char buf[64];
        size_t n = 0;
        while (ps->p < ps->end && n < sizeof buf - 1 && strchr("+-0123456789.eE", *ps->p)) buf[n++] = *ps->p++;
        buf[n] = 0;
        out->type = HXE_J_NUM;
        out->num = strtod(buf, NULL);
    } else r = -1;
    ps->depth--;
    if (r) { hxe_json_free(out); memset(out, 0, sizeof *out); }
    return r;
}

int hxe_json_parse(const char *text, size_t len, hxe_json *out) {
    parser ps = { text, text + len, 0 };
    if (value(&ps, out)) return -1;
    ws(&ps);
    if (ps.p != ps.end) { hxe_json_free(out); return -1; }
    return 0;
}

void hxe_json_free(hxe_json *j) {
    if (!j) return;
    for (int i = 0; i < j->n; i++) {
        hxe_json_free(&j->kids[i]);
        if (j->keys) free(j->keys[i]);
    }
    free(j->kids);
    free(j->keys);
    free(j->str);
    memset(j, 0, sizeof *j);
}

const hxe_json *hxe_json_get(const hxe_json *o, const char *key) {
    if (!o || o->type != HXE_J_OBJ) return NULL;
    for (int i = 0; i < o->n; i++) if (o->keys[i] && !strcmp(o->keys[i], key)) return &o->kids[i];
    return NULL;
}

const char *hxe_json_str(const hxe_json *o, const char *key, const char *dflt) {
    const hxe_json *v = hxe_json_get(o, key);
    return v && v->type == HXE_J_STR ? v->str : dflt;
}

double hxe_json_num(const hxe_json *o, const char *key, double dflt) {
    const hxe_json *v = hxe_json_get(o, key);
    return v && v->type == HXE_J_NUM ? v->num : dflt;
}

bool hxe_json_bool(const hxe_json *o, const char *key, bool dflt) {
    const hxe_json *v = hxe_json_get(o, key);
    return v && v->type == HXE_J_BOOL ? v->b : dflt;
}

static void grow(hxe_jbuf *b, size_t more) {
    if (b->n + more + 1 <= b->cap) return;
    size_t cap = b->cap ? b->cap : 256;
    while (cap < b->n + more + 1) cap *= 2;
    char *s = realloc(b->s, cap);
    if (!s) abort();
    b->s = s;
    b->cap = cap;
}

void hxe_jb_add(hxe_jbuf *b, const char *s) {
    size_t n = strlen(s);
    grow(b, n);
    memcpy(b->s + b->n, s, n + 1);
    b->n += n;
}

void hxe_jb_addf(hxe_jbuf *b, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    grow(b, (size_t)n);
    va_start(ap, fmt);
    vsnprintf(b->s + b->n, (size_t)n + 1, fmt, ap);
    va_end(ap);
    b->n += (size_t)n;
}

void hxe_jb_str(hxe_jbuf *b, const char *s) {
    grow(b, 2);
    b->s[b->n++] = '"';
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        char esc[8];
        switch (*p) {
        case '"':  hxe_jb_add(b, "\\\""); continue;
        case '\\': hxe_jb_add(b, "\\\\"); continue;
        case '\n': hxe_jb_add(b, "\\n"); continue;
        case '\r': hxe_jb_add(b, "\\r"); continue;
        case '\t': hxe_jb_add(b, "\\t"); continue;
        }
        if (*p < 0x20) { snprintf(esc, sizeof esc, "\\u%04x", *p); hxe_jb_add(b, esc); continue; }
        grow(b, 1);
        b->s[b->n++] = (char)*p;
    }
    grow(b, 1);
    b->s[b->n++] = '"';
    b->s[b->n] = 0;
}

void hxe_jb_free(hxe_jbuf *b) {
    free(b->s);
    memset(b, 0, sizeof *b);
}
