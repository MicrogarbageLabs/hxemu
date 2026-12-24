/* hxe_lines.h -- DWARF line tables (.debug_line, versions 2 to 5): which
 * source line each code address belongs to, and which addresses a source line
 * starts at. The debugger uses them both ways: a breakpoint set on a line, and
 * the line shown for the PC. Code addresses are bytes. */
#ifndef HXE_LINES_H
#define HXE_LINES_H

#include "hxe_elf.h"

typedef struct hxe_line_range {
    uint32_t lo, hi;         /* [lo, hi) */
    uint32_t line;
    uint16_t file;           /* index into files */
    uint8_t  stmt;           /* a statement starts at lo */
} hxe_line_range;

typedef struct hxe_lines {
    hxe_line_range *r;       /* sorted by lo */
    int             n;
    char          **files;   /* full paths, as the compiler recorded them */
    int             nfiles;
} hxe_lines;

int  hxe_lines_load(hxe_lines *l, const hxe_elf *e, char *err, size_t errlen);   /* 0 ok; no table is ok too */
void hxe_lines_free(hxe_lines *l);
/* the range holding addr, or NULL */
const hxe_line_range *hxe_lines_at(const hxe_lines *l, uint32_t addr);
/* where a breakpoint on path:line goes: the lowest statement address of that
 * line, or of the first line after it that has code (within 50 lines; *actual
 * says which). path matches a recorded file exactly, or by its trailing
 * components. Returns the number of addresses (one per function the line's
 * code is in, up to max), 0 if none. */
int  hxe_lines_addrs(const hxe_lines *l, const char *path, int line, uint32_t *out, int max, int *actual);
/* whether file index f is the file named path (exactly, or by its trailing components) */
int  hxe_lines_same_file(const hxe_lines *l, int f, const char *path);

#endif
