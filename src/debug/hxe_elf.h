/* hxe_elf.h -- what the debugger needs from a firmware's ELF file: its
 * sections (for DWARF) and its symbols (functions and variables, by name and
 * by address). 32-bit ELF, either byte order. */
#ifndef HXE_ELF_H
#define HXE_ELF_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef struct hxe_elf_sym {
    char    *name;
    uint32_t value;          /* as the linker saw it (AVR data at 0x800000 + address) */
    uint32_t size;
    uint8_t  type;           /* STT_OBJECT 1, STT_FUNC 2; 0 an untyped label (assembly) */
} hxe_elf_sym;

typedef struct hxe_elf {
    uint8_t     *img;
    size_t       len;
    int          be;
    uint16_t     machine;    /* EM_AVR 83, EM_ARM 40, EM_RISCV 243 */
    hxe_elf_sym *syms;
    int          nsyms;
} hxe_elf;

int  hxe_elf_open(hxe_elf *e, const char *path, char *err, size_t errlen);   /* 0 ok */
int  hxe_elf_from_memory(hxe_elf *e, const uint8_t *img, size_t len, char *err, size_t errlen); /* copies img */
void hxe_elf_close(hxe_elf *e);
/* a section's bytes, or NULL */
const uint8_t *hxe_elf_section(const hxe_elf *e, const char *name, size_t *len);
/* the function (or assembly label) containing addr (code addresses in bytes), or NULL */
const hxe_elf_sym *hxe_elf_func_at(const hxe_elf *e, uint32_t addr);
const hxe_elf_sym *hxe_elf_find(const hxe_elf *e, const char *name);

/* strnlen, which C11 doesn't have */
static inline size_t hxe_strnlen(const char *s, size_t n) {
    const char *z = memchr(s, 0, n);
    return z ? (size_t)(z - s) : n;
}

uint16_t hxe_elf_u16(const hxe_elf *e, const uint8_t *p);
uint32_t hxe_elf_u32(const hxe_elf *e, const uint8_t *p);

#endif
