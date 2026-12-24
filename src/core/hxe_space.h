/* hxe_space.h -- address spaces.
 *
 * A CPU core declares the spaces it uses (AVR: PROGRAM, DATA, EEPROM;
 * Cortex-M and RISC-V: one), and the chip fills each with a map. The core
 * never knows what is at an address: it reads and writes the space, and the
 * map routes the access to memory or to a peripheral's handler.
 *
 * The map is a page table of 256-byte pages. A RAM or ROM page points at its
 * memory, so most accesses are an index and a load. An I/O page has a slot
 * per address naming the device and register that answer there. The same
 * device mapped at two places (AVR's I/O window, aliased SRAM) is two slots
 * with the same handler.
 *
 * Every access says who makes it. A debugger's read must have no side effects
 * (reading a UART's data register from gdb must not take the byte), so
 * handlers look at hxe_access.debug. */
#ifndef HXE_SPACE_H
#define HXE_SPACE_H

#include <stdbool.h>
#include <stdint.h>

#define HXE_PAGE_BITS 8
#define HXE_PAGE_SIZE (1u << HXE_PAGE_BITS)

typedef enum { HXE_ACC_DATA, HXE_ACC_FETCH, HXE_ACC_DMA, HXE_ACC_DEBUG } hxe_acc_kind;

typedef struct hxe_access {
    hxe_acc_kind kind;
    bool         debug;      /* no side effects: a debugger or a UI looking */
    uint32_t     pc;         /* the instruction making it, for messages */
} hxe_access;

typedef uint8_t (*hxe_io_read)(void *dev, unsigned reg, const hxe_access *a);
typedef void    (*hxe_io_write)(void *dev, unsigned reg, uint8_t v, const hxe_access *a);

typedef struct hxe_io_slot {
    hxe_io_read  rd;         /* NULL: reads as unmapped */
    hxe_io_write wr;         /* NULL: writes are ignored (read-only) */
    void        *dev;
    unsigned     reg;        /* the device's own number for this register */
    const char  *name;       /* for messages and the register view */
} hxe_io_slot;

enum { HXE_PAGE_NONE, HXE_PAGE_RAM, HXE_PAGE_ROM, HXE_PAGE_IO };

typedef struct hxe_page {
    uint8_t     *mem;        /* RAM and ROM: the page's first byte */
    hxe_io_slot *io;         /* I/O: HXE_PAGE_SIZE slots */
    uint8_t      kind;
} hxe_page;

typedef struct hxe_space hxe_space;
typedef void (*hxe_unmapped_fn)(void *ctx, hxe_space *s, uint32_t addr, bool write, uint8_t v, const hxe_access *a);

struct hxe_space {
    const char     *name;
    uint32_t        size;
    hxe_page       *pages;
    uint32_t        npages;
    hxe_unmapped_fn unmapped;   /* an access with nothing behind it */
    void           *unmapped_ctx;
};

int  hxe_space_init(hxe_space *s, const char *name, uint32_t size);
void hxe_space_free(hxe_space *s);

/* base and size page-aligned; the memory is the caller's */
void hxe_space_map_ram(hxe_space *s, uint32_t base, uint32_t size, uint8_t *mem);
void hxe_space_map_rom(hxe_space *s, uint32_t base, uint32_t size, const uint8_t *mem);
/* one address answered by a device's register; a page partly mapped as I/O
 * is all I/O (its other addresses unmapped) */
void hxe_space_map_io(hxe_space *s, uint32_t addr, const char *name,
                      hxe_io_read rd, hxe_io_write wr, void *dev, unsigned reg);
const hxe_io_slot *hxe_space_slot(const hxe_space *s, uint32_t addr);   /* NULL if not I/O */

uint8_t hxe_space_read_slow(hxe_space *s, uint32_t addr, const hxe_access *a);
void    hxe_space_write_slow(hxe_space *s, uint32_t addr, uint8_t v, const hxe_access *a);

static inline uint8_t hxe_read8(hxe_space *s, uint32_t addr, const hxe_access *a) {
    if (addr < s->size) {
        const hxe_page *p = &s->pages[addr >> HXE_PAGE_BITS];
        if (p->kind == HXE_PAGE_RAM || p->kind == HXE_PAGE_ROM) return p->mem[addr & (HXE_PAGE_SIZE - 1)];
    }
    return hxe_space_read_slow(s, addr, a);
}

static inline void hxe_write8(hxe_space *s, uint32_t addr, uint8_t v, const hxe_access *a) {
    if (addr < s->size) {
        const hxe_page *p = &s->pages[addr >> HXE_PAGE_BITS];
        if (p->kind == HXE_PAGE_RAM) { p->mem[addr & (HXE_PAGE_SIZE - 1)] = v; return; }
    }
    hxe_space_write_slow(s, addr, v, a);
}

#endif
