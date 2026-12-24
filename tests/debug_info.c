/* tests/debug_info.c -- the ELF and DWARF readers on real firmware: the
 * symbols of fw/tick.c (built with -g by fw/build.sh, embedded in
 * tests/fw_debug.h) and its line table both ways. hxci tests. */
#define HXTESTS_IMPLEMENTATION
#define HXTESTS_SUITE "debug_info"
#include "hxtests.h"
#include "debug/hxe_elf.h"
#include "debug/hxe_lines.h"
#include "fw_debug.h"

#include <stdbool.h>
#include <string.h>

static hxe_elf elf;
static hxe_lines lines;

static void load(void) {
    char err[200] = "";
    hxe_lines_free(&lines);
    hxe_elf_close(&elf);
    int r = hxe_elf_from_memory(&elf, fw_tick_elf, sizeof fw_tick_elf, err, sizeof err);
    if (r) hxtests_note("%s", err);
    HXREQUIRE(r == 0);
    HXREQUIRE(hxe_lines_load(&lines, &elf, err, sizeof err) == 0);
}

HXTEST(symbols) {
    load();
    HXCHECK_EQ_INT(elf.machine, 83);                     /* EM_AVR */
    const hxe_elf_sym *m = hxe_elf_find(&elf, "main");
    HXREQUIRE(m != NULL);
    HXCHECK_EQ_INT(m->type, 2);
    HXCHECK(m->size > 20);
    HXCHECK(hxe_elf_func_at(&elf, m->value + 4) == m);
    const hxe_elf_sym *isr = hxe_elf_find(&elf, "__vector_14");
    HXREQUIRE(isr != NULL);
    const hxe_elf_sym *ticks = hxe_elf_find(&elf, "ticks");
    HXREQUIRE(ticks != NULL);
    HXCHECK_EQ_INT(ticks->type, 1);
    HXCHECK(ticks->value >= 0x800100);                   /* in SRAM, as the linker sees it */
    HXCHECK_EQ_INT(ticks->size, 1);
    HXCHECK(hxe_elf_find(&elf, "__init") != NULL);       /* an assembly label */
}

HXTEST(files) {
    load();
    int tick = -1, crt0 = -1;
    for (int i = 0; i < lines.nfiles; i++) {
        if (hxe_lines_same_file(&lines, i, "fw/tick.c")) tick = i;
        if (hxe_lines_same_file(&lines, i, "fw/crt0.S")) crt0 = i;
    }
    HXCHECK(tick >= 0);
    HXCHECK(crt0 >= 0);
    if (tick >= 0) {
        HXCHECK(hxe_lines_same_file(&lines, tick, "/somewhere/hxemu/fw/tick.c"));   /* an IDE's absolute path */
        HXCHECK(!hxe_lines_same_file(&lines, tick, "ick.c"));                       /* whole components only */
    }
}

HXTEST(address_to_line) {
    load();
    const hxe_elf_sym *m = hxe_elf_find(&elf, "main");
    HXREQUIRE(m != NULL);
    const hxe_line_range *r = hxe_lines_at(&lines, m->value);
    HXREQUIRE(r != NULL);
    HXCHECK(hxe_lines_same_file(&lines, r->file, "fw/tick.c"));
    HXCHECK(r->line >= 13 && r->line <= 14);             /* main's opening line or its first statement */
    const hxe_elf_sym *init = hxe_elf_find(&elf, "__init");
    r = hxe_lines_at(&lines, init->value);
    HXREQUIRE(r != NULL);
    HXCHECK(hxe_lines_same_file(&lines, r->file, "fw/crt0.S"));
    HXCHECK_EQ_INT((int)r->line, 20);                    /* clr r1 */
}

HXTEST(line_to_address) {
    load();
    uint32_t a[4];
    int actual = 0;
    /* the ISR on line 10 */
    int n = hxe_lines_addrs(&lines, "fw/tick.c", 10, a, 4, &actual);
    HXREQUIRE(n >= 1);
    HXCHECK_EQ_INT(actual, 10);
    const hxe_elf_sym *isr = hxe_elf_find(&elf, "__vector_14");
    const hxe_elf_sym *isr2 = hxe_elf_find(&elf, "__vector_18");
    bool in_isr = false;
    for (int i = 0; i < n; i++)
        if ((a[i] >= isr->value && a[i] < isr->value + isr->size)) in_isr = true;
    HXCHECK(in_isr);
    (void)isr2;
    /* a blank line slides to the next line with code */
    n = hxe_lines_addrs(&lines, "fw/tick.c", 12, a, 4, &actual);
    HXCHECK(n >= 1);
    HXCHECK(actual > 12);
    /* line 24, PORTB = 1, is inside main */
    n = hxe_lines_addrs(&lines, "/abs/path/fw/tick.c", 24, a, 4, &actual);
    HXREQUIRE(n >= 1);
    HXCHECK_EQ_INT(actual, 24);
    const hxe_elf_sym *m = hxe_elf_find(&elf, "main");
    HXCHECK(a[0] >= m->value && a[0] < m->value + m->size);
    const hxe_line_range *r = hxe_lines_at(&lines, a[0]);
    HXCHECK_EQ_INT((int)r->line, 24);
    /* a file that isn't there */
    HXCHECK_EQ_INT(hxe_lines_addrs(&lines, "other.c", 10, a, 4, &actual), 0);
}

HXTESTS_MAIN()
