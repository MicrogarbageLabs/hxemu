/* hxe_load.c */
#include "hxe_load.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static long fail(char *err, size_t errlen, const char *fmt, ...) {
    if (err && errlen) {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(err, errlen, fmt, ap);
        va_end(ap);
    }
    return -1;
}

static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

long hxe_load_ihex(const char *text, size_t len, uint8_t *mem, uint32_t size, char *err, size_t errlen) {
    uint32_t base = 0;
    long high = 0;
    int line = 0;
    size_t i = 0;
    while (i < len) {
        while (i < len && (text[i] == '\r' || text[i] == '\n' || text[i] == ' ' || text[i] == '\t')) {
            if (text[i] == '\n') line++;
            i++;
        }
        if (i >= len) break;
        if (text[i] != ':') return fail(err, errlen, "line %d: a HEX record starts with ':'", line + 1);
        i++;
        uint8_t rec[260];
        int n = 0;
        while (i + 1 < len && hexval(text[i]) >= 0 && hexval(text[i + 1]) >= 0 && n < (int)sizeof rec) {
            rec[n++] = (uint8_t)(hexval(text[i]) << 4 | hexval(text[i + 1]));
            i += 2;
        }
        if (n < 5 || n != rec[0] + 5) return fail(err, errlen, "line %d: a record of the wrong length", line + 1);
        uint8_t sum = 0;
        for (int k = 0; k < n; k++) sum = (uint8_t)(sum + rec[k]);
        if (sum) return fail(err, errlen, "line %d: bad checksum", line + 1);
        uint32_t addr = (uint32_t)(rec[1] << 8 | rec[2]);
        switch (rec[3]) {
        case 0x00:
            for (int k = 0; k < rec[0]; k++) {
                uint32_t a = base + addr + (uint32_t)k;
                if (a >= size) return fail(err, errlen, "line %d: byte at 0x%X is past the %u-byte memory", line + 1, a, size);
                mem[a] = rec[4 + k];
                if ((long)a + 1 > high) high = (long)a + 1;
            }
            break;
        case 0x01: return high;
        case 0x02: base = (uint32_t)(rec[4] << 8 | rec[5]) << 4; break;
        case 0x04: base = (uint32_t)(rec[4] << 8 | rec[5]) << 16; break;
        case 0x03: case 0x05: break;                    /* start addresses */
        default: return fail(err, errlen, "line %d: unknown record type %02X", line + 1, rec[3]);
        }
    }
    return high;
}

static uint32_t rd32(const uint8_t *p, int be) {
    return be ? (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3] : (uint32_t)p[3] << 24 | p[2] << 16 | p[1] << 8 | p[0];
}
static uint16_t rd16(const uint8_t *p, int be) { return be ? (uint16_t)(p[0] << 8 | p[1]) : (uint16_t)(p[1] << 8 | p[0]); }

long hxe_load_elf(const uint8_t *img, size_t len, uint8_t *mem, uint32_t size, uint32_t data_base,
                  char *err, size_t errlen) {
    if (len < 52 || memcmp(img, "\177ELF", 4)) return fail(err, errlen, "not an ELF file");
    if (img[4] != 1) return fail(err, errlen, "only 32-bit ELF files are loaded");
    int be = img[5] == 2;
    uint32_t phoff = rd32(img + 28, be);
    uint16_t phentsize = rd16(img + 42, be), phnum = rd16(img + 44, be);
    if (phoff + (uint64_t)phentsize * phnum > len) return fail(err, errlen, "program headers past the end of the file");
    long high = 0;
    for (unsigned i = 0; i < phnum; i++) {
        const uint8_t *ph = img + phoff + (size_t)i * phentsize;
        if (rd32(ph, be) != 1) continue;                /* PT_LOAD */
        uint32_t off = rd32(ph + 4, be), paddr = rd32(ph + 12, be), filesz = rd32(ph + 16, be);
        if (!filesz) continue;
        if (data_base && paddr >= data_base) continue;
        if (off + (uint64_t)filesz > len) return fail(err, errlen, "segment %u past the end of the file", i);
        if (paddr + (uint64_t)filesz > size)
            return fail(err, errlen, "segment %u (0x%X, %u bytes) doesn't fit the %u-byte memory", i, paddr, filesz, size);
        memcpy(mem + paddr, img + off, filesz);
        if ((long)(paddr + filesz) > high) high = (long)(paddr + filesz);
    }
    return high;
}

long hxe_load_image(const uint8_t *img, size_t len, uint8_t *mem, uint32_t size, uint32_t data_base,
                    char *err, size_t errlen) {
    if (len >= 4 && !memcmp(img, "\177ELF", 4)) return hxe_load_elf(img, len, mem, size, data_base, err, errlen);
    return hxe_load_ihex((const char *)img, len, mem, size, err, errlen);
}

long hxe_load_file(const char *path, uint8_t *mem, uint32_t size, uint32_t data_base, char *err, size_t errlen) {
    FILE *f = fopen(path, "rb");
    if (!f) return fail(err, errlen, "can't open %s", path);
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n < 0 || n > 64L * 1024 * 1024) { fclose(f); return fail(err, errlen, "%s: unreasonable size", path); }
    uint8_t *buf = malloc((size_t)n + 1);
    if (!buf) { fclose(f); return fail(err, errlen, "out of memory"); }
    size_t got = fread(buf, 1, (size_t)n, f);
    fclose(f);
    long r = hxe_load_image(buf, got, mem, size, data_base, err, errlen);
    free(buf);
    return r;
}
