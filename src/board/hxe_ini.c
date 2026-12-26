/* hxe_ini.c */
#include "hxe_ini.h"

#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *dupn(const char *s, size_t n) {
    char *d = malloc(n + 1);
    if (!d) return NULL;
    memcpy(d, s, n);
    d[n] = 0;
    return d;
}

static void trim(const char **b, const char **e) {
    while (*b < *e && isspace((unsigned char)**b)) (*b)++;
    while (*e > *b && isspace((unsigned char)(*e)[-1])) (*e)--;
}

hxe_ini_section *hxe_ini_section_get(hxe_ini *ini, const char *name) {
    for (int i = 0; i < ini->nsecs; i++) if (!strcmp(ini->secs[i].name, name)) return &ini->secs[i];
    return NULL;
}

hxe_ini_key *hxe_ini_key_get(hxe_ini_section *s, const char *key) {
    if (!s) return NULL;
    for (int i = 0; i < s->nkeys; i++)
        if (!strcmp(s->keys[i].key, key)) { s->keys[i].used = 1; return &s->keys[i]; }
    return NULL;
}

const char *hxe_ini_get(hxe_ini_section *s, const char *key) {
    hxe_ini_key *k = hxe_ini_key_get(s, key);
    return k ? k->value : NULL;
}

int hxe_ini_parse(hxe_ini *ini, const char *text, const char *file, const char *dir, char *err, size_t errlen) {
    char **files = realloc(ini->files, sizeof *files * (size_t)(ini->nfiles + 1));
    if (!files) { snprintf(err, errlen, "%s: out of memory", file); return -1; }
    ini->files = files;
    char *fname = dupn(file, strlen(file));
    if (!fname) { snprintf(err, errlen, "%s: out of memory", file); return -1; }
    ini->files[ini->nfiles++] = fname;
    hxe_ini_section *cur = NULL;
    int line = 0;
    for (const char *p = text; *p; ) {
        const char *e = strchr(p, '\n');
        if (!e) e = p + strlen(p);
        line++;
        const char *b = p, *end = e;
        p = *e ? e + 1 : e;
        /* a comment: '#' or ';' at the start or after whitespace, outside quotes */
        bool inq = false;
        for (const char *c = b; c < end; c++) {
            if (*c == '"') inq = !inq;
            if (!inq && (*c == '#' || *c == ';') && (c == b || isspace((unsigned char)c[-1]))) { end = c; break; }
        }
        trim(&b, &end);
        if (b == end) continue;
        if (*b == '[') {
            if (end[-1] != ']') { snprintf(err, errlen, "%s:%d: a section header needs its ']'", file, line); return -1; }
            const char *nb = b + 1, *ne = end - 1;
            trim(&nb, &ne);
            char *name = dupn(nb, (size_t)(ne - nb));
            if (!name) goto oom;
            cur = hxe_ini_section_get(ini, name);
            if (cur) { free(name); continue; }
            if (ini->nsecs == ini->cap) {
                int cap = ini->cap ? ini->cap * 2 : 8;
                hxe_ini_section *n = realloc(ini->secs, sizeof *n * (size_t)cap);
                if (!n) { free(name); goto oom; }
                ini->secs = n;
                ini->cap = cap;
            }
            cur = &ini->secs[ini->nsecs++];
            *cur = (hxe_ini_section){ .name = name, .dir = dupn(dir, strlen(dir)), .file = fname, .line = line };
            if (!cur->dir) goto oom;
            continue;
        }
        const char *eq = memchr(b, '=', (size_t)(end - b));
        if (!eq) { snprintf(err, errlen, "%s:%d: expected key = value", file, line); return -1; }
        if (!cur) { snprintf(err, errlen, "%s:%d: a key before any [section]", file, line); return -1; }
        const char *kb = b, *ke = eq, *vb = eq + 1, *ve = end;
        trim(&kb, &ke);
        trim(&vb, &ve);
        if (kb == ke) { snprintf(err, errlen, "%s:%d: a value with no key", file, line); return -1; }
        if (ve - vb >= 2 && *vb == '"' && ve[-1] == '"') { vb++; ve--; }
        char *key = dupn(kb, (size_t)(ke - kb)), *value = dupn(vb, (size_t)(ve - vb));
        if (!key || !value) { free(key); free(value); goto oom; }
        hxe_ini_key *k = NULL;
        for (int i = 0; i < cur->nkeys; i++) if (!strcmp(cur->keys[i].key, key)) k = &cur->keys[i];
        if (k) {                                         /* seen again: the new value wins */
            free(key);
            free(k->value);
            k->value = value;
            k->file = fname;
            k->line = line;
            if (strcmp(cur->dir, dir)) { free(cur->dir); cur->dir = dupn(dir, strlen(dir)); if (!cur->dir) goto oom; }
            continue;
        }
        if (cur->nkeys == cur->cap) {
            int cap = cur->cap ? cur->cap * 2 : 8;
            hxe_ini_key *n = realloc(cur->keys, sizeof *n * (size_t)cap);
            if (!n) { free(key); free(value); goto oom; }
            cur->keys = n;
            cur->cap = cap;
        }
        cur->keys[cur->nkeys++] = (hxe_ini_key){ .key = key, .value = value, .file = fname, .line = line };
    }
    return 0;
oom:
    snprintf(err, errlen, "%s:%d: out of memory", file, line);
    return -1;
}

void hxe_ini_free(hxe_ini *ini) {
    for (int i = 0; i < ini->nsecs; i++) {
        hxe_ini_section *s = &ini->secs[i];
        for (int k = 0; k < s->nkeys; k++) { free(s->keys[k].key); free(s->keys[k].value); }
        free(s->keys);
        free(s->name);
        free(s->dir);
    }
    free(ini->secs);
    for (int i = 0; i < ini->nfiles; i++) free(ini->files[i]);
    free(ini->files);
    *ini = (hxe_ini){ 0 };
}
