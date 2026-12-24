/* hxe_elf.c */
#include "hxe_elf.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

uint16_t hxe_elf_u16(const hxe_elf *e, const uint8_t *p) {
    return e->be ? (uint16_t)(p[0] << 8 | p[1]) : (uint16_t)(p[1] << 8 | p[0]);
}
uint32_t hxe_elf_u32(const hxe_elf *e, const uint8_t *p) {
    return e->be ? (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]
                 : (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0];
}

static int fail(char *err, size_t errlen, const char *msg) {
    if (err && errlen) snprintf(err, errlen, "%s", msg);
    return -1;
}

typedef struct { uint32_t name, type, offset, size, link, entsize; } shdr;

static int section_header(const hxe_elf *e, unsigned i, shdr *s) {
    uint32_t shoff = hxe_elf_u32(e, e->img + 32);
    uint16_t shentsize = hxe_elf_u16(e, e->img + 46), shnum = hxe_elf_u16(e, e->img + 48);
    if (i >= shnum || shoff + (uint64_t)(i + 1) * shentsize > e->len) return -1;
    const uint8_t *p = e->img + shoff + (size_t)i * shentsize;
    *s = (shdr){ hxe_elf_u32(e, p), hxe_elf_u32(e, p + 4), hxe_elf_u32(e, p + 16), hxe_elf_u32(e, p + 20),
                 hxe_elf_u32(e, p + 24), hxe_elf_u32(e, p + 36) };
    if (s->type != 8 && s->offset + (uint64_t)s->size > e->len) return -1;   /* SHT_NOBITS has no bytes */
    return 0;
}

const uint8_t *hxe_elf_section(const hxe_elf *e, const char *name, size_t *len) {
    uint16_t shnum = hxe_elf_u16(e, e->img + 48), shstrndx = hxe_elf_u16(e, e->img + 50);
    shdr strs;
    if (section_header(e, shstrndx, &strs)) return NULL;
    for (unsigned i = 0; i < shnum; i++) {
        shdr s;
        if (section_header(e, i, &s) || s.name >= strs.size) continue;
        const char *n = (const char *)e->img + strs.offset + s.name;
        if (hxe_strnlen(n, strs.size - s.name) < strs.size - s.name && !strcmp(n, name) && s.type != 8) {
            if (len) *len = s.size;
            return e->img + s.offset;
        }
    }
    return NULL;
}

static int load_symbols(hxe_elf *e) {
    uint16_t shnum = hxe_elf_u16(e, e->img + 48);
    for (unsigned i = 0; i < shnum; i++) {
        shdr s, str;
        if (section_header(e, i, &s) || s.type != 2) continue;   /* SHT_SYMTAB */
        if (section_header(e, s.link, &str) || s.entsize < 16) return -1;
        unsigned n = s.size / s.entsize;
        e->syms = calloc(n ? n : 1, sizeof *e->syms);
        if (!e->syms) return -1;
        for (unsigned k = 0; k < n; k++) {
            const uint8_t *p = e->img + s.offset + (size_t)k * s.entsize;
            uint32_t nm = hxe_elf_u32(e, p);
            uint8_t type = p[12] & 0xF;
            uint16_t shndx = hxe_elf_u16(e, p + 14);
            /* objects, functions, and untyped labels (assembly code); not sections or files */
            if (type > 2 || nm >= str.size || shndx == 0) continue;
            const char *name = (const char *)e->img + str.offset + nm;
            size_t nl = hxe_strnlen(name, str.size - nm);
            if (!nl || nl == str.size - nm || name[0] == '.' || (type == 0 && name[0] == '$')) continue;
            hxe_elf_sym *y = &e->syms[e->nsyms++];
            y->name = malloc(nl + 1);
            if (!y->name) return -1;
            memcpy(y->name, name, nl + 1);
            y->value = hxe_elf_u32(e, p + 4);
            y->size = hxe_elf_u32(e, p + 8);
            y->type = type;
        }
        return 0;
    }
    return 0;
}

int hxe_elf_from_memory(hxe_elf *e, const uint8_t *img, size_t len, char *err, size_t errlen) {
    memset(e, 0, sizeof *e);
    if (len < 52 || memcmp(img, "\177ELF", 4)) return fail(err, errlen, "not an ELF file");
    if (img[4] != 1) return fail(err, errlen, "only 32-bit ELF files are read");
    e->img = malloc(len);
    if (!e->img) return fail(err, errlen, "out of memory");
    memcpy(e->img, img, len);
    e->len = len;
    e->be = img[5] == 2;
    e->machine = hxe_elf_u16(e, e->img + 18);
    if (load_symbols(e)) { hxe_elf_close(e); return fail(err, errlen, "a broken symbol table"); }
    return 0;
}

int hxe_elf_open(hxe_elf *e, const char *path, char *err, size_t errlen) {
    memset(e, 0, sizeof *e);
    FILE *f = fopen(path, "rb");
    if (!f) { if (err) snprintf(err, errlen, "can't open %s", path); return -1; }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n <= 0 || n > 256L * 1024 * 1024) { fclose(f); return fail(err, errlen, "unreasonable file size"); }
    uint8_t *buf = malloc((size_t)n);
    if (!buf) { fclose(f); return fail(err, errlen, "out of memory"); }
    size_t got = fread(buf, 1, (size_t)n, f);
    fclose(f);
    int r = hxe_elf_from_memory(e, buf, got, err, errlen);
    free(buf);
    return r;
}

void hxe_elf_close(hxe_elf *e) {
    for (int i = 0; i < e->nsyms; i++) free(e->syms[i].name);
    free(e->syms);
    free(e->img);
    memset(e, 0, sizeof *e);
}

const hxe_elf_sym *hxe_elf_func_at(const hxe_elf *e, uint32_t addr) {
    const hxe_elf_sym *best = NULL;
    for (int i = 0; i < e->nsyms; i++) {
        const hxe_elf_sym *y = &e->syms[i];
        if ((y->type != 2 && y->type != 0) || y->value > addr) continue;
        if (y->size ? addr < y->value + y->size : true) {
            if (!best || y->value > best->value || (y->value == best->value && y->size && !best->size)) best = y;
        }
    }
    /* a sized symbol must contain addr; an unsized one (assembly labels) is the nearest below */
    if (best && best->size && addr >= best->value + best->size) return NULL;
    return best;
}

const hxe_elf_sym *hxe_elf_find(const hxe_elf *e, const char *name) {
    for (int i = 0; i < e->nsyms; i++) if (!strcmp(e->syms[i].name, name)) return &e->syms[i];
    return NULL;
}
