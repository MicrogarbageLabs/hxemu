/* hxe_lines.c -- the line-number program of DWARF 2-5, section 6.2. */
#include "hxe_lines.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { const uint8_t *p, *end; int bad; } rd;

static uint64_t uleb(rd *r) {
    uint64_t v = 0;
    int shift = 0;
    while (r->p < r->end) {
        uint8_t b = *r->p++;
        if (shift < 64) v |= (uint64_t)(b & 0x7F) << shift;
        shift += 7;
        if (!(b & 0x80)) return v;
    }
    r->bad = 1;
    return v;
}

static int64_t sleb(rd *r) {
    int64_t v = 0;
    int shift = 0;
    uint8_t b = 0;
    while (r->p < r->end) {
        b = *r->p++;
        if (shift < 64) v |= (int64_t)(b & 0x7F) << shift;
        shift += 7;
        if (!(b & 0x80)) break;
    }
    if (shift < 64 && (b & 0x40)) v |= -((int64_t)1 << shift);
    return v;
}

static uint64_t fixed(rd *r, int n, int be) {
    if (r->end - r->p < n) { r->bad = 1; r->p = r->end; return 0; }
    uint64_t v = 0;
    for (int i = 0; i < n; i++) v |= (uint64_t)r->p[be ? n - 1 - i : i] << (8 * i);
    r->p += n;
    return v;
}

static const char *cstr(rd *r) {
    const char *s = (const char *)r->p;
    while (r->p < r->end && *r->p) r->p++;
    if (r->p >= r->end) { r->bad = 1; return ""; }
    r->p++;
    return s;
}

static const char *strp(const uint8_t *sec, size_t len, uint64_t off) {
    if (!sec || off >= len) return "";
    const char *s = (const char *)sec + off;
    return hxe_strnlen(s, len - off) < len - off ? s : "";
}

/* a/b/./c/../d -> a/b/d; keeps a leading / */
static char *join(const char *dir, const char *name) {
    size_t dl = dir ? strlen(dir) : 0, nl = strlen(name);
    char *s = malloc(dl + nl + 2);
    if (!s) return NULL;
    if (name[0] == '/' || !dl || (nl > 1 && name[1] == ':')) memcpy(s, name, nl + 1);
    else { memcpy(s, dir, dl); s[dl] = '/'; memcpy(s + dl + 1, name, nl + 1); }
    /* tidy . and .. components */
    char *in = s;
    char *parts[256];
    int np = 0;
    int abs = *in == '/';
    while (*in) {
        while (*in == '/') in++;
        if (!*in) break;
        char *start = in;
        while (*in && *in != '/') in++;
        size_t len = (size_t)(in - start);
        if (len == 1 && start[0] == '.') continue;
        if (len == 2 && start[0] == '.' && start[1] == '.' && np && strcmp(parts[np - 1], "..")) { np--; continue; }
        if (*in) *in++ = 0;
        if (np < 256) parts[np++] = start;
    }
    char *t = malloc(dl + nl + 3);
    if (!t) { free(s); return NULL; }
    char *w = t;
    if (abs) *w++ = '/';
    for (int i = 0; i < np; i++) {
        size_t len = strlen(parts[i]);
        memcpy(w, parts[i], len);
        w += len;
        if (i + 1 < np) *w++ = '/';
    }
    *w = 0;
    free(s);
    return t;
}

typedef struct { uint32_t addr, line; uint16_t file; uint8_t stmt, end; } row;

static int add_file(hxe_lines *l, char *path) {
    for (int i = 0; i < l->nfiles; i++) if (!strcmp(l->files[i], path)) { free(path); return i; }
    char **f = realloc(l->files, sizeof *f * (size_t)(l->nfiles + 1));
    if (!f) { free(path); return 0; }
    l->files = f;
    l->files[l->nfiles] = path;
    return l->nfiles++;
}

static int cmp_range(const void *a, const void *b) {
    const hxe_line_range *x = a, *y = b;
    return x->lo < y->lo ? -1 : x->lo > y->lo;
}

int hxe_lines_load(hxe_lines *l, const hxe_elf *e, char *err, size_t errlen) {
    memset(l, 0, sizeof *l);
    size_t len, lslen = 0, slen = 0;
    const uint8_t *sec = hxe_elf_section(e, ".debug_line", &len);
    const uint8_t *line_str = hxe_elf_section(e, ".debug_line_str", &lslen);
    const uint8_t *dstr = hxe_elf_section(e, ".debug_str", &slen);
    if (!sec) return 0;
    rd all = { sec, sec + len, 0 };
    row *rows = NULL;
    int nrows = 0, cap = 0;

    while (all.p < all.end && !all.bad) {
        uint64_t unit_len = fixed(&all, 4, e->be);
        int off64 = 0;
        if (unit_len == 0xFFFFFFFFu) { unit_len = fixed(&all, 8, e->be); off64 = 1; }
        if (unit_len > (uint64_t)(all.end - all.p)) break;
        rd u = { all.p, all.p + unit_len, 0 };
        all.p += unit_len;
        int ver = (int)fixed(&u, 2, e->be);
        if (ver < 2 || ver > 5) continue;
        int addr_size = 4;
        if (ver >= 5) { addr_size = (int)fixed(&u, 1, 0); fixed(&u, 1, 0); }
        uint64_t hlen = fixed(&u, off64 ? 8 : 4, e->be);
        const uint8_t *prog = u.p + hlen;
        if (prog > u.end) continue;
        int min_len = (int)fixed(&u, 1, 0);
        if (ver >= 4) fixed(&u, 1, 0);                 /* maximum_operations_per_instruction */
        int def_stmt = (int)fixed(&u, 1, 0);
        int line_base = (int8_t)fixed(&u, 1, 0);
        int line_range = (int)fixed(&u, 1, 0);
        int opbase = (int)fixed(&u, 1, 0);
        if (!line_range || opbase < 1) continue;
        uint8_t oplen[256] = { 0 };
        for (int i = 1; i < opbase; i++) oplen[i] = (uint8_t)fixed(&u, 1, 0);

        /* directories and files: this unit's file numbers to global file indices */
        const char *dirs[256];
        int ndirs = 0;
        int fmap[512];
        int nfmap = 0;
        if (ver < 5) {
            dirs[ndirs++] = NULL;                       /* 0: the compilation directory (unknown here) */
            for (;;) { const char *d = cstr(&u); if (!*d || u.bad) break; if (ndirs < 256) dirs[ndirs++] = d; }
            fmap[nfmap++] = 0;                          /* files count from 1 */
            for (;;) {
                const char *name = cstr(&u);
                if (!*name || u.bad) break;
                uint64_t di = uleb(&u); uleb(&u); uleb(&u);
                if (nfmap < 512) fmap[nfmap++] = add_file(l, join(di < (uint64_t)ndirs ? dirs[di] : NULL, name));
            }
        } else {
            for (int pass = 0; pass < 2; pass++) {      /* 0: directories, 1: files */
                int nfmt = (int)fixed(&u, 1, 0);
                uint64_t fmt[16][2];
                for (int i = 0; i < nfmt && i < 16; i++) { fmt[i][0] = uleb(&u); fmt[i][1] = uleb(&u); }
                uint64_t count = uleb(&u);
                for (uint64_t k = 0; k < count && !u.bad; k++) {
                    const char *path = "";
                    uint64_t dir = 0;
                    for (int i = 0; i < nfmt && i < 16; i++) {
                        uint64_t v = 0;
                        const char *s = NULL;
                        switch (fmt[i][1]) {
                        case 0x08: s = cstr(&u); break;                                         /* string */
                        case 0x1f: s = strp(line_str, lslen, fixed(&u, off64 ? 8 : 4, e->be)); break;   /* line_strp */
                        case 0x0e: s = strp(dstr, slen, fixed(&u, off64 ? 8 : 4, e->be)); break;  /* strp */
                        case 0x0f: v = uleb(&u); break;                                         /* udata */
                        case 0x0b: v = fixed(&u, 1, e->be); break;
                        case 0x05: v = fixed(&u, 2, e->be); break;
                        case 0x06: v = fixed(&u, 4, e->be); break;
                        case 0x07: v = fixed(&u, 8, e->be); break;
                        case 0x1e: u.p += 16; if (u.p > u.end) u.bad = 1; break;               /* data16 (MD5) */
                        case 0x09: { uint64_t n = uleb(&u); u.p += n; if (u.p > u.end) u.bad = 1; break; }   /* block */
                        default: u.bad = 1; break;
                        }
                        if (fmt[i][0] == 1 && s) path = s;      /* DW_LNCT_path */
                        if (fmt[i][0] == 2) dir = v;            /* DW_LNCT_directory_index */
                    }
                    if (pass == 0) { if (ndirs < 256) dirs[ndirs++] = path; }
                    else if (nfmap < 512) fmap[nfmap++] = add_file(l, join(dir < (uint64_t)ndirs ? dirs[dir] : NULL, path));
                }
            }
        }
        if (u.bad) continue;

        /* the program */
        rd p = { prog, u.end, 0 };
        uint32_t addr = 0, line = 1;
        unsigned file = 1;
        int stmt = def_stmt;
        if (ver >= 5) file = 1;
        while (p.p < p.end && !p.bad) {
            uint8_t op = *p.p++;
            int emit = 0, end = 0;
            if (op >= opbase) {
                int adj = op - opbase;
                addr += (uint32_t)((adj / line_range) * min_len);
                line += (uint32_t)(line_base + adj % line_range);
                emit = 1;
            } else if (op == 0) {
                uint64_t n = uleb(&p);
                const uint8_t *next = p.p + n;
                if (!n || next > p.end) break;
                uint8_t sub = *p.p++;
                if (sub == 1) { emit = 1; end = 1; }
                else if (sub == 2) addr = (uint32_t)fixed(&p, (int)n - 1 < addr_size ? (int)n - 1 : addr_size, e->be);
                p.p = next;
            } else {
                switch (op) {
                case 1: emit = 1; break;
                case 2: addr += (uint32_t)(uleb(&p) * (uint64_t)min_len); break;
                case 3: line += (uint32_t)sleb(&p); break;
                case 4: file = (unsigned)uleb(&p); break;
                case 5: uleb(&p); break;
                case 6: stmt = !stmt; break;
                case 8: addr += (uint32_t)(((255 - opbase) / line_range) * min_len); break;
                case 9: addr += (uint32_t)fixed(&p, 2, e->be); break;
                default: for (int i = 0; i < oplen[op]; i++) uleb(&p); break;
                }
            }
            if (emit) {
                if (nrows == cap) {
                    cap = cap ? cap * 2 : 256;
                    row *nr = realloc(rows, sizeof *rows * (size_t)cap);
                    if (!nr) { free(rows); return -1; }
                    rows = nr;
                }
                int fi = file < (unsigned)nfmap ? fmap[file] : (nfmap ? fmap[nfmap - 1] : 0);
                rows[nrows++] = (row){ addr, line, (uint16_t)fi, (uint8_t)stmt, (uint8_t)end };
                if (end) { addr = 0; line = 1; file = 1; stmt = def_stmt; }
            }
        }
    }

    /* rows to ranges: each row covers up to the next row of its sequence */
    l->r = malloc(sizeof *l->r * (size_t)(nrows ? nrows : 1));
    if (!l->r) { free(rows); return -1; }
    for (int i = 0; i + 1 < nrows; i++) {
        if (rows[i].end || rows[i + 1].addr <= rows[i].addr) continue;
        l->r[l->n++] = (hxe_line_range){ rows[i].addr, rows[i + 1].addr, rows[i].line, rows[i].file, rows[i].stmt };
    }
    free(rows);
    qsort(l->r, (size_t)l->n, sizeof *l->r, cmp_range);
    (void)err; (void)errlen;
    return 0;
}

void hxe_lines_free(hxe_lines *l) {
    for (int i = 0; i < l->nfiles; i++) free(l->files[i]);
    free(l->files);
    free(l->r);
    memset(l, 0, sizeof *l);
}

const hxe_line_range *hxe_lines_at(const hxe_lines *l, uint32_t addr) {
    int lo = 0, hi = l->n - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (l->r[mid].hi <= addr) lo = mid + 1;
        else if (l->r[mid].lo > addr) hi = mid - 1;
        else return &l->r[mid];
    }
    return NULL;
}

int hxe_lines_same_file(const hxe_lines *l, int f, const char *path) {
    if (f < 0 || f >= l->nfiles) return 0;
    const char *a = l->files[f];
    if (!strcmp(a, path)) return 1;
    /* trailing components: "fw/tick.c" matches "/home/x/hxemu/fw/tick.c" */
    size_t al = strlen(a), pl = strlen(path);
    const char *longer = al >= pl ? a : path, *shorter = al >= pl ? path : a;
    size_t ll = al >= pl ? al : pl, sl = al >= pl ? pl : al;
    while (sl && (shorter[0] == '.' && shorter[1] == '/')) { shorter += 2; sl -= 2; }
    if (!sl || strcmp(longer + ll - sl, shorter)) return 0;
    return ll == sl || longer[ll - sl - 1] == '/';
}

int hxe_lines_addrs(const hxe_lines *l, const char *path, int line, uint32_t *out, int max, int *actual) {
    for (int want = line; want < line + 50; want++) {
        int n = 0;
        for (int i = 0; i < l->n; i++) {
            const hxe_line_range *r = &l->r[i];
            if (!r->stmt || (int)r->line != want || !hxe_lines_same_file(l, r->file, path)) continue;
            /* the first range of each contiguous run of this line: one address per place it's compiled */
            if (i > 0 && l->r[i - 1].hi == r->lo && l->r[i - 1].line == r->line && l->r[i - 1].file == r->file) continue;
            bool dup = false;
            for (int k = 0; k < n; k++) if (out[k] == r->lo) dup = true;
            if (!dup && n < max) out[n++] = r->lo;
        }
        if (n) { if (actual) *actual = want; return n; }
    }
    return 0;
}
