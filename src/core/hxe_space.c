/* hxe_space.c -- page tables, and the slow path: I/O, ROM writes, holes. */
#include "hxe_space.h"

#include <stdlib.h>

int hxe_space_init(hxe_space *s, const char *name, uint32_t size) {
    *s = (hxe_space){ .name = name, .size = size };
    s->npages = (size + HXE_PAGE_SIZE - 1) >> HXE_PAGE_BITS;
    s->pages = calloc(s->npages ? s->npages : 1, sizeof *s->pages);
    return s->pages ? 0 : -1;
}

void hxe_space_free(hxe_space *s) {
    for (uint32_t i = 0; i < s->npages; i++) free(s->pages[i].io);
    free(s->pages);
    *s = (hxe_space){ 0 };
}

static void map_mem(hxe_space *s, uint32_t base, uint32_t size, uint8_t *mem, uint8_t kind) {
    for (uint32_t off = 0; off < size; off += HXE_PAGE_SIZE) {
        uint32_t i = (base + off) >> HXE_PAGE_BITS;
        if (i >= s->npages) break;
        free(s->pages[i].io);
        s->pages[i] = (hxe_page){ .mem = mem + off, .kind = kind };
    }
}

void hxe_space_map_ram(hxe_space *s, uint32_t base, uint32_t size, uint8_t *mem) {
    map_mem(s, base, size, mem, HXE_PAGE_RAM);
}

void hxe_space_map_rom(hxe_space *s, uint32_t base, uint32_t size, const uint8_t *mem) {
    map_mem(s, base, size, (uint8_t *)mem, HXE_PAGE_ROM);
}

void hxe_space_map_io(hxe_space *s, uint32_t addr, const char *name,
                      hxe_io_read rd, hxe_io_write wr, void *dev, unsigned reg) {
    uint32_t i = addr >> HXE_PAGE_BITS;
    if (i >= s->npages) return;
    hxe_page *p = &s->pages[i];
    if (p->kind != HXE_PAGE_IO) {
        p->io = calloc(HXE_PAGE_SIZE, sizeof *p->io);
        if (!p->io) abort();
        p->mem = NULL;
        p->kind = HXE_PAGE_IO;
    }
    p->io[addr & (HXE_PAGE_SIZE - 1)] = (hxe_io_slot){ rd, wr, dev, reg, name };
}

const hxe_io_slot *hxe_space_slot(const hxe_space *s, uint32_t addr) {
    if (addr >= s->size) return NULL;
    const hxe_page *p = &s->pages[addr >> HXE_PAGE_BITS];
    if (p->kind != HXE_PAGE_IO) return NULL;
    const hxe_io_slot *slot = &p->io[addr & (HXE_PAGE_SIZE - 1)];
    return slot->rd || slot->wr ? slot : NULL;
}

uint8_t hxe_space_read_slow(hxe_space *s, uint32_t addr, const hxe_access *a) {
    if (addr < s->size) {
        hxe_page *p = &s->pages[addr >> HXE_PAGE_BITS];
        if (p->kind == HXE_PAGE_RAM || p->kind == HXE_PAGE_ROM) return p->mem[addr & (HXE_PAGE_SIZE - 1)];
        if (p->kind == HXE_PAGE_IO) {
            hxe_io_slot *slot = &p->io[addr & (HXE_PAGE_SIZE - 1)];
            if (slot->rd) return slot->rd(slot->dev, slot->reg, a);
            if (slot->wr) return 0;   /* write-only */
        }
    }
    if (s->unmapped && !a->debug) s->unmapped(s->unmapped_ctx, s, addr, false, 0, a);
    return 0;
}

void hxe_space_write_slow(hxe_space *s, uint32_t addr, uint8_t v, const hxe_access *a) {
    if (addr < s->size) {
        hxe_page *p = &s->pages[addr >> HXE_PAGE_BITS];
        if (p->kind == HXE_PAGE_RAM) { p->mem[addr & (HXE_PAGE_SIZE - 1)] = v; return; }
        if (p->kind == HXE_PAGE_IO) {
            hxe_io_slot *slot = &p->io[addr & (HXE_PAGE_SIZE - 1)];
            if (slot->wr) { slot->wr(slot->dev, slot->reg, v, a); return; }
            if (slot->rd) return;   /* read-only: the write is ignored, as on the chip */
        }
    }
    if (s->unmapped) s->unmapped(s->unmapped_ctx, s, addr, true, v, a);
}
