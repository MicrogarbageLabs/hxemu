/* tests/avr_isa.c -- the AVR core instruction by instruction: results, every
 * SREG flag and the cycle counts, from programs assembled here (the encoders
 * below follow the AVR Instruction Set Manual's opcode tables). Each program
 * ends in BREAK, which stops the core. hxci tests. */
#define HXTESTS_IMPLEMENTATION
#define HXTESTS_SUITE "avr_isa"
#include "hxtests.h"
#include "avr/hxe_avr.h"

#include <string.h>

/* ---- a bare core: 32 KB of flash, 2 KB of SRAM at 0x100, one test register ---- */

static uint8_t flash[32768];
static uint8_t sram[2048];
static hxe_space data;
static hxe_sched sched;
static hxe_avr cpu;
static unsigned pc;               /* where the next instruction goes, in words */
static uint8_t ioreg[64];         /* data 0x20-0x5F: plain storage, for SBI/IN/OUT */
static int acked;

static uint8_t io_rd(void *dev, unsigned reg, const hxe_access *a) { (void)dev; (void)a; return ioreg[reg]; }
static void io_wr(void *dev, unsigned reg, uint8_t v, const hxe_access *a) { (void)dev; (void)a; ioreg[reg] = v; }
static void ack(void *ctx, hxe_avr *c, int vec) { (void)ctx; hxe_avr_irq(c, vec, false); acked = vec; }

static void setup(void) {
    memset(flash, 0xFF, sizeof flash);
    memset(sram, 0, sizeof sram);
    memset(ioreg, 0, sizeof ioreg);
    hxe_space_free(&data);
    hxe_space_init(&data, "data", 0x900);
    for (unsigned a = 0x20; a < 0x60; a++)
        if (a != 0x5D && a != 0x5E && a != 0x5F) hxe_space_map_io(&data, a, "T", io_rd, io_wr, NULL, a - 0x20);
    hxe_space_map_ram(&data, 0x100, 0x800, sram);
    hxe_sched_init(&sched);
    hxe_avr_init(&cpu, &hxe_avr_avr5, flash, sizeof flash, &data, 0x8FF, &sched, 16000000);
    cpu.hooks = (hxe_avr_hooks){ .irq_ack = ack };
    pc = 0;
    acked = -1;
}

static void w(uint16_t op) { flash[pc * 2] = (uint8_t)op; flash[pc * 2 + 1] = (uint8_t)(op >> 8); pc++; }

/* run to the BREAK; the cycles it took, BREAK's own not counted */
static int run(void) {
    int cycles = 0;
    for (int i = 0; i < 100000 && cpu.state != HXE_AVR_STOPPED; i++) {
        int n = hxe_avr_step(&cpu);
        if (cpu.state != HXE_AVR_STOPPED) cycles += n;
    }
    return cycles;
}

/* ---- encoders ---- */
enum { ADD = 0x0C00, ADC = 0x1C00, SUB = 0x1800, SBC = 0x0800, CP = 0x1400, CPC = 0x0400,
       AND = 0x2000, EOR = 0x2400, OR = 0x2800, MOV = 0x2C00, CPSE = 0x1000, MUL = 0x9C00 };
enum { LDI = 0xE000, CPI = 0x3000, SBCI = 0x4000, SUBI = 0x5000, ORI = 0x6000, ANDI = 0x7000 };
enum { COM = 0x9400, NEG = 0x9401, SWAP = 0x9402, INC = 0x9403, ASR = 0x9405, LSR = 0x9406,
       ROR = 0x9407, DEC = 0x940A, POP = 0x900F, PUSH = 0x920F };
enum { NOP = 0x0000, SEI = 0x9478, CLI = 0x94F8, SEC = 0x9408, CLC = 0x9488, SEZ = 0x9418,
       CLZ = 0x9498, RET = 0x9508, RETI = 0x9518, BREAK = 0x9598, LPM0 = 0x95C8, IJMP = 0x9409,
       ICALL = 0x9509, SLEEP = 0x9588 };

static void rr(uint16_t base, int d, int r) { w((uint16_t)(base | ((r & 0x10) << 5) | ((d & 0x1F) << 4) | (r & 0x0F))); }
static void ik(uint16_t base, int d, int k) { w((uint16_t)(base | ((k & 0xF0) << 4) | ((d - 16) << 4) | (k & 0x0F))); }
static void dd(uint16_t base, int d) { w((uint16_t)(base | (d << 4))); }
static void adiw(int d, int k) { w((uint16_t)(0x9600 | ((k & 0x30) << 2) | (((d - 24) / 2) << 4) | (k & 0xF))); }
static void sbiw(int d, int k) { w((uint16_t)(0x9700 | ((k & 0x30) << 2) | (((d - 24) / 2) << 4) | (k & 0xF))); }
static void rjmp(int k) { w((uint16_t)(0xC000 | (k & 0xFFF))); }
static void rcall(int k) { w((uint16_t)(0xD000 | (k & 0xFFF))); }
static void brbs(int s, int k) { w((uint16_t)(0xF000 | ((k & 0x7F) << 3) | s)); }
static void brbc(int s, int k) { w((uint16_t)(0xF400 | ((k & 0x7F) << 3) | s)); }
static void jmp_(uint16_t base, uint32_t k) { w((uint16_t)(base | (((k >> 16) & 0x3E) << 3) | ((k >> 16) & 1))); w((uint16_t)k); }
static void jmp(uint32_t k) { jmp_(0x940C, k); }
static void call(uint32_t k) { jmp_(0x940E, k); }
static void in(int d, int a) { w((uint16_t)(0xB000 | ((a & 0x30) << 5) | (d << 4) | (a & 0xF))); }
static void out(int a, int r) { w((uint16_t)(0xB800 | ((a & 0x30) << 5) | (r << 4) | (a & 0xF))); }
static void bitio(uint16_t base, int a, int b) { w((uint16_t)(base | (a << 3) | b)); }   /* CBI 98, SBIC 99, SBI 9A, SBIS 9B */
static void bitreg(uint16_t base, int r, int b) { w((uint16_t)(base | (r << 4) | b)); }  /* BLD F8, BST FA, SBRC FC, SBRS FE */
static void ldd(int d, int y, int q, int st) {
    w((uint16_t)(0x8000 | (st ? 0x0200 : 0) | (y ? 0x0008 : 0) | ((q & 0x20) << 8) | ((q & 0x18) << 7) | (q & 7) | (d << 4)));
}
static void lds(int d, uint16_t k) { dd(0x9000, d); w(k); }
static void sts(uint16_t k, int r) { dd(0x9200, r); w(k); }
static void movw(int d, int r) { w((uint16_t)(0x0100 | ((d / 2) << 4) | (r / 2))); }
static void muls(int d, int r) { w((uint16_t)(0x0200 | ((d - 16) << 4) | (r - 16))); }
static void mulsu_(uint16_t base, int d, int r) { w((uint16_t)(base | ((d - 16) << 4) | (r - 16))); }

#define SREG_IS(v) HXCHECK_EQ_INT(cpu.sreg, (v))

/* ---- arithmetic ---- */

HXTEST(add_flags) {
    setup();
    ik(LDI, 16, 0x7F); ik(LDI, 17, 0x01); rr(ADD, 16, 17); w(BREAK);
    HXCHECK_EQ_INT(run(), 3);
    HXCHECK_EQ_INT(cpu.r[16], 0x80);
    SREG_IS(HXE_SREG_H | HXE_SREG_V | HXE_SREG_N);           /* S = N ^ V = 0 */

    setup();
    ik(LDI, 16, 0xFF); ik(LDI, 17, 0x01); rr(ADD, 16, 17); w(BREAK);
    run();
    HXCHECK_EQ_INT(cpu.r[16], 0x00);
    SREG_IS(HXE_SREG_H | HXE_SREG_C | HXE_SREG_Z);
}

HXTEST(adc_and_rol) {
    setup();
    w(SEC); ik(LDI, 16, 0x10); ik(LDI, 17, 0x20); rr(ADC, 16, 17); w(BREAK);
    run();
    HXCHECK_EQ_INT(cpu.r[16], 0x31);
    SREG_IS(0);
    setup();                                                  /* ROL = ADC Rd,Rd */
    w(SEC); ik(LDI, 16, 0x81); rr(ADC, 16, 16); w(BREAK);
    run();
    HXCHECK_EQ_INT(cpu.r[16], 0x03);
    SREG_IS(HXE_SREG_C | HXE_SREG_V | HXE_SREG_S);            /* bit 7 out, sign changed */
}

HXTEST(sub_flags) {
    setup();
    ik(LDI, 16, 0x00); ik(LDI, 17, 0x01); rr(SUB, 16, 17); w(BREAK);
    run();
    HXCHECK_EQ_INT(cpu.r[16], 0xFF);
    SREG_IS(HXE_SREG_C | HXE_SREG_N | HXE_SREG_S | HXE_SREG_H);
    setup();
    ik(LDI, 16, 0x80); ik(SUBI, 16, 0x01); w(BREAK);
    run();
    HXCHECK_EQ_INT(cpu.r[16], 0x7F);
    SREG_IS(HXE_SREG_V | HXE_SREG_S | HXE_SREG_H);
}

HXTEST(cpc_keeps_z_sticky) {
    setup();                      /* 0x0100 vs 0x0100: equal */
    ik(LDI, 16, 0x00); ik(LDI, 17, 0x01); ik(LDI, 18, 0x00); ik(LDI, 19, 0x01);
    rr(CP, 16, 18); rr(CPC, 17, 19); w(BREAK);
    run();
    HXCHECK(cpu.sreg & HXE_SREG_Z);
    setup();                      /* 0x0001 vs 0x0000: the high bytes match, but Z stays clear */
    ik(LDI, 16, 0x01); ik(LDI, 17, 0x00); ik(LDI, 18, 0x00); ik(LDI, 19, 0x00);
    rr(CP, 16, 18); rr(CPC, 17, 19); w(BREAK);
    run();
    HXCHECK(!(cpu.sreg & HXE_SREG_Z));
    HXCHECK(!(cpu.sreg & HXE_SREG_C));
    setup();                      /* SBCI as the high half of a 16-bit subtract: 0x0100 - 0x0001 */
    ik(LDI, 24, 0x00); ik(LDI, 25, 0x01); ik(SUBI, 24, 0x01); ik(SBCI, 25, 0x00); w(BREAK);
    run();
    HXCHECK_EQ_INT(cpu.r[24], 0xFF);
    HXCHECK_EQ_INT(cpu.r[25], 0x00);
    HXCHECK(!(cpu.sreg & HXE_SREG_Z));                        /* 0x00FF isn't zero */
    HXCHECK(!(cpu.sreg & HXE_SREG_C));
}

HXTEST(adiw_sbiw) {
    setup();
    ik(LDI, 24, 0x00); ik(LDI, 25, 0x00); sbiw(24, 1); w(BREAK);
    HXCHECK_EQ_INT(run(), 4);
    HXCHECK_EQ_INT(cpu.r[24] | (cpu.r[25] << 8), 0xFFFF);
    SREG_IS(HXE_SREG_C | HXE_SREG_N | HXE_SREG_S);
    setup();
    ik(LDI, 30, 0xFF); ik(LDI, 31, 0x7F); adiw(30, 1); w(BREAK);
    run();
    HXCHECK_EQ_INT(cpu.r[30] | (cpu.r[31] << 8), 0x8000);
    SREG_IS(HXE_SREG_V | HXE_SREG_N);
    setup();
    ik(LDI, 26, 0xC2); ik(LDI, 27, 0xFF); adiw(26, 63); w(BREAK);   /* -62 + 63 = 1 */
    run();
    HXCHECK_EQ_INT(cpu.r[26] | (cpu.r[27] << 8), 0x0001);
    SREG_IS(HXE_SREG_C);
}

HXTEST(multiply) {
    setup();
    ik(LDI, 16, 200); ik(LDI, 17, 100); rr(MUL, 16, 17); w(BREAK);
    HXCHECK_EQ_INT(run(), 4);
    HXCHECK_EQ_INT(cpu.r[0] | (cpu.r[1] << 8), 20000);
    SREG_IS(0);
    setup();
    ik(LDI, 16, 0xFE); ik(LDI, 17, 3); muls(16, 17); w(BREAK);          /* -2 * 3 */
    run();
    HXCHECK_EQ_INT(cpu.r[0] | (cpu.r[1] << 8), 0xFFFA);
    SREG_IS(HXE_SREG_C);
    setup();
    ik(LDI, 16, 0xFF); ik(LDI, 17, 0xFF); mulsu_(0x0300, 16, 17); w(BREAK);   /* -1 * 255 */
    run();
    HXCHECK_EQ_INT(cpu.r[0] | (cpu.r[1] << 8), 0xFF01);
    SREG_IS(HXE_SREG_C);
    setup();
    ik(LDI, 16, 0x80); ik(LDI, 17, 0x80); mulsu_(0x0308, 16, 17); w(BREAK);   /* FMUL 0.5 * 0.5 = 0.25 */
    run();
    HXCHECK_EQ_INT(cpu.r[0] | (cpu.r[1] << 8), 0x8000);
    SREG_IS(0);
    setup();
    ik(LDI, 16, 0x80); ik(LDI, 17, 0x80); mulsu_(0x0380, 16, 17); w(BREAK);   /* FMULS -1 * -1 overflows to -1 */
    run();
    HXCHECK_EQ_INT(cpu.r[0] | (cpu.r[1] << 8), 0x8000);
    SREG_IS(0);
    setup();
    ik(LDI, 16, 0xC0); ik(LDI, 17, 0x80); mulsu_(0x0388, 16, 17); w(BREAK);   /* FMULSU -0.5 * 1.0 */
    run();
    HXCHECK_EQ_INT(cpu.r[0] | (cpu.r[1] << 8), 0xC000);
    SREG_IS(HXE_SREG_C);
}

HXTEST(single_operand) {
    setup();
    ik(LDI, 16, 0x80); dd(NEG, 16); w(BREAK); run();
    HXCHECK_EQ_INT(cpu.r[16], 0x80); SREG_IS(HXE_SREG_C | HXE_SREG_N | HXE_SREG_V);
    setup();
    ik(LDI, 16, 0x01); dd(NEG, 16); w(BREAK); run();
    HXCHECK_EQ_INT(cpu.r[16], 0xFF); SREG_IS(HXE_SREG_C | HXE_SREG_N | HXE_SREG_S | HXE_SREG_H);
    setup();
    ik(LDI, 16, 0x0F); dd(COM, 16); w(BREAK); run();
    HXCHECK_EQ_INT(cpu.r[16], 0xF0); SREG_IS(HXE_SREG_C | HXE_SREG_N | HXE_SREG_S);
    setup();
    ik(LDI, 16, 0x7F); dd(INC, 16); w(BREAK); run();
    HXCHECK_EQ_INT(cpu.r[16], 0x80); SREG_IS(HXE_SREG_V | HXE_SREG_N);
    setup();
    ik(LDI, 16, 0x80); dd(DEC, 16); w(BREAK); run();
    HXCHECK_EQ_INT(cpu.r[16], 0x7F); SREG_IS(HXE_SREG_V | HXE_SREG_S);
    setup();
    ik(LDI, 16, 0x81); dd(ASR, 16); w(BREAK); run();
    HXCHECK_EQ_INT(cpu.r[16], 0xC0); SREG_IS(HXE_SREG_C | HXE_SREG_N | HXE_SREG_S);
    setup();
    ik(LDI, 16, 0x01); dd(LSR, 16); w(BREAK); run();
    HXCHECK_EQ_INT(cpu.r[16], 0x00); SREG_IS(HXE_SREG_C | HXE_SREG_Z | HXE_SREG_V | HXE_SREG_S);
    setup();
    w(SEC); ik(LDI, 16, 0x02); dd(ROR, 16); w(BREAK); run();
    HXCHECK_EQ_INT(cpu.r[16], 0x81); SREG_IS(HXE_SREG_N | HXE_SREG_V);
    setup();
    ik(LDI, 16, 0x3C); dd(SWAP, 16); w(BREAK); run();
    HXCHECK_EQ_INT(cpu.r[16], 0xC3); SREG_IS(0);
}

HXTEST(logic) {
    setup();
    w(SEC); ik(LDI, 16, 0xF0); ik(LDI, 17, 0x0F); rr(AND, 16, 17); w(BREAK); run();
    HXCHECK_EQ_INT(cpu.r[16], 0); SREG_IS(HXE_SREG_C | HXE_SREG_Z);      /* C untouched */
    setup();
    ik(LDI, 16, 0xF0); ik(ORI, 16, 0x0F); w(BREAK); run();
    HXCHECK_EQ_INT(cpu.r[16], 0xFF); SREG_IS(HXE_SREG_N | HXE_SREG_S);
    setup();
    ik(LDI, 16, 0xAA); rr(EOR, 16, 16); ik(LDI, 17, 0x5A); ik(ANDI, 17, 0x0F); w(BREAK); run();
    HXCHECK_EQ_INT(cpu.r[16], 0); HXCHECK_EQ_INT(cpu.r[17], 0x0A); SREG_IS(0);
    setup();
    ik(LDI, 16, 0x12); ik(LDI, 17, 0x34); movw(2, 16); rr(MOV, 5, 17); w(BREAK);
    HXCHECK_EQ_INT(run(), 4);
    HXCHECK_EQ_INT(cpu.r[2], 0x12); HXCHECK_EQ_INT(cpu.r[3], 0x34); HXCHECK_EQ_INT(cpu.r[5], 0x34);
}

HXTEST(bits) {
    setup();
    ik(LDI, 16, 0x08); bitreg(0xFA00, 16, 3); bitreg(0xF800, 17, 6); w(BREAK); run();   /* BST, BLD */
    HXCHECK(cpu.sreg & HXE_SREG_T);
    HXCHECK_EQ_INT(cpu.r[17], 0x40);
    setup();
    w(0x9468); w(0x94E8); w(BREAK); run();                                              /* SET, CLT */
    SREG_IS(0);
}

/* ---- control flow ---- */

HXTEST(loop_cycles) {
    setup();
    ik(LDI, 16, 5); dd(DEC, 16); brbc(1, -2); w(BREAK);      /* BRNE back to the DEC */
    HXCHECK_EQ_INT(run(), 1 + 5 + 4 * 2 + 1);
    HXCHECK_EQ_INT(cpu.r[16], 0);
}

HXTEST(call_ret) {
    setup();
    call(0x100); w(BREAK);
    pc = 0x100; ik(LDI, 20, 0x42); w(RET);
    HXCHECK_EQ_INT(run(), 4 + 1 + 4);
    HXCHECK_EQ_INT(cpu.r[20], 0x42);
    HXCHECK_EQ_INT(cpu.sp, 0x8FF);
    HXCHECK_EQ_INT(sram[0x8FF - 0x100], 0x02);               /* return address 0x0002: low byte first */
    HXCHECK_EQ_INT(sram[0x8FE - 0x100], 0x00);
    HXCHECK_EQ_INT(cpu.pc * 2, 0x0004);                       /* stopped on the BREAK at word 2 */
}

HXTEST(rcall_rjmp_negative) {
    setup();
    rjmp(3);                    /* 0: to 4 */
    ik(LDI, 21, 7); w(RET);     /* 1, 2: the subroutine */
    w(BREAK);                   /* 3 */
    rcall(-4);                  /* 4: to 1 */
    rjmp(-3);                   /* 5: to 3 */
    HXCHECK_EQ_INT(run(), 2 + 3 + 1 + 4 + 2);
    HXCHECK_EQ_INT(cpu.r[21], 7);
}

HXTEST(ijmp_icall_jmp) {
    setup();
    ik(LDI, 30, 0x40); ik(LDI, 31, 0x00); w(ICALL); jmp(0x50);
    pc = 0x40; ik(LDI, 22, 1); w(RET);
    pc = 0x50; ik(LDI, 30, 0x60); w(IJMP);
    pc = 0x60; w(BREAK);
    HXCHECK_EQ_INT(run(), 1 + 1 + 3 + 1 + 4 + 3 + 1 + 2);
    HXCHECK_EQ_INT(cpu.r[22], 1);
    HXCHECK_EQ_INT(cpu.pc, 0x60);
}

HXTEST(skips) {
    setup();                    /* CPSE equal over a two-word LDS: 3 cycles */
    ik(LDI, 16, 9); ik(LDI, 17, 9); rr(CPSE, 16, 17); lds(18, 0x0100); ik(LDI, 19, 1); w(BREAK);
    HXCHECK_EQ_INT(run(), 1 + 1 + 3 + 1);
    HXCHECK_EQ_INT(cpu.r[19], 1);
    setup();                    /* SBRS on a clear bit: no skip, 1 cycle */
    ik(LDI, 16, 0); bitreg(0xFE00, 16, 0); ik(LDI, 19, 2); w(BREAK);
    HXCHECK_EQ_INT(run(), 1 + 1 + 1);
    HXCHECK_EQ_INT(cpu.r[19], 2);
    setup();                    /* SBRC on a clear bit: skips one word, 2 cycles */
    ik(LDI, 16, 0); bitreg(0xFC00, 16, 7); ik(LDI, 19, 2); w(BREAK);
    HXCHECK_EQ_INT(run(), 1 + 2);
    HXCHECK_EQ_INT(cpu.r[19], 0);
}

HXTEST(branches_on_each_flag) {
    /* for each SREG bit: set it, BRBS over an LDI; clear it, BRBC over an LDI */
    for (int s = 0; s < 7; s++) {
        setup();
        w((uint16_t)(0x9408 | (s << 4)));      /* BSET s */
        brbs(s, 1); ik(LDI, 16, 1);
        w((uint16_t)(0x9488 | (s << 4)));      /* BCLR s */
        brbc(s, 1); ik(LDI, 17, 1);
        w(BREAK);
        run();
        HXCHECK_EQ_INT(cpu.r[16], 0);
        HXCHECK_EQ_INT(cpu.r[17], 0);
    }
}

/* ---- memory ---- */

HXTEST(loads_and_stores) {
    setup();
    ik(LDI, 26, 0x00); ik(LDI, 27, 0x02);      /* X = 0x200 */
    ik(LDI, 16, 0xA1); dd(0x920D, 16);          /* ST X+, r16 */
    ik(LDI, 16, 0xA2); dd(0x920D, 16);
    dd(0x900E, 17);                             /* LD r17, -X  (0xA2) */
    ik(LDI, 28, 0x00); ik(LDI, 29, 0x02);      /* Y = 0x200 */
    ldd(18, 1, 0, 0);                           /* LD r18, Y   (0xA1) */
    ldd(18, 1, 63, 1);                          /* STD Y+63, r18 */
    ik(LDI, 30, 0x3F); ik(LDI, 31, 0x02);      /* Z = 0x23F */
    ldd(19, 0, 0, 0);                           /* LD r19, Z */
    sts(0x0300, 19); lds(20, 0x0300);
    dd(0x9209, 20);                             /* ST Y+, r20 */
    w(BREAK);
    /* LDI x2, (LDI, ST X+) x2, LD -X, LDI x2, LD Y, STD, LDI x2, LD Z, STS, LDS, ST Y+ */
    HXCHECK_EQ_INT(run(), 2 + (1 + 2) * 2 + 2 + 2 + 2 + 2 + 2 + 2 + 2 + 2 + 2);
    HXCHECK_EQ_INT(cpu.r[17], 0xA2);
    HXCHECK_EQ_INT(cpu.r[18], 0xA1);
    HXCHECK_EQ_INT(sram[0x23F - 0x100], 0xA1);
    HXCHECK_EQ_INT(cpu.r[19], 0xA1);
    HXCHECK_EQ_INT(cpu.r[20], 0xA1);
    HXCHECK_EQ_INT(sram[0x200 - 0x100], 0xA1);
    HXCHECK_EQ_INT(cpu.r[28], 0x01);           /* Y advanced */
    HXCHECK_EQ_INT(cpu.r[26], 0x01);           /* X back to 0x201 */
}

HXTEST(push_pop_and_registers_in_data) {
    setup();
    ik(LDI, 16, 0x5A); dd(PUSH, 16); dd(POP, 17);
    ik(LDI, 26, 16); ik(LDI, 27, 0); dd(0x900C, 18);    /* LD r18, X with X = 16: reads R16 */
    w(BREAK);
    HXCHECK_EQ_INT(run(), 1 + 2 + 2 + 1 + 1 + 2);
    HXCHECK_EQ_INT(cpu.r[17], 0x5A);
    HXCHECK_EQ_INT(cpu.r[18], 0x5A);
    HXCHECK_EQ_INT(cpu.sp, 0x8FF);
}

HXTEST(lpm) {
    setup();
    ik(LDI, 30, 0x00); ik(LDI, 31, 0x02);      /* Z = byte 0x200 */
    w(LPM0); dd(0x9005, 16); dd(0x9004, 17); w(BREAK);
    flash[0x200] = 0x11; flash[0x201] = 0x22;
    HXCHECK_EQ_INT(run(), 1 + 1 + 3 + 3 + 3);
    HXCHECK_EQ_INT(cpu.r[0], 0x11);
    HXCHECK_EQ_INT(cpu.r[16], 0x11);
    HXCHECK_EQ_INT(cpu.r[17], 0x22);
}

HXTEST(io_space) {
    setup();
    ik(LDI, 16, 0x55); out(0x05, 16);           /* data 0x25 */
    bitio(0x9A00, 0x05, 1);                     /* SBI: 0x57 */
    bitio(0x9800, 0x05, 0);                     /* CBI: 0x56 */
    in(17, 0x05);
    bitio(0x9B00, 0x05, 1); ik(LDI, 18, 1);     /* SBIS skips */
    bitio(0x9900, 0x05, 1); ik(LDI, 19, 1);     /* SBIC doesn't */
    in(20, 0x3F);                               /* SREG through I/O */
    ik(LDI, 21, 0xF0); out(0x3D, 21);           /* SPL */
    w(BREAK);
    run();
    HXCHECK_EQ_INT(ioreg[0x05], 0x56);
    HXCHECK_EQ_INT(cpu.r[17], 0x56);
    HXCHECK_EQ_INT(cpu.r[18], 0);
    HXCHECK_EQ_INT(cpu.r[19], 1);
    HXCHECK_EQ_INT(cpu.r[20], cpu.sreg);
    HXCHECK_EQ_INT(cpu.sp, 0x8F0);
}

/* ---- interrupts ---- */

HXTEST(interrupt_entry_and_reti) {
    setup();
    w(SEI); w(NOP); w(NOP); ik(LDI, 16, 1); w(BREAK);
    pc = 32; ik(LDI, 17, 2); w(RETI);           /* vector 16 at word 32 */
    hxe_avr_irq(&cpu, 16, true);
    int c1 = hxe_avr_step(&cpu);                /* SEI */
    int c2 = hxe_avr_step(&cpu);                /* the NOP after SEI runs first */
    HXCHECK_EQ_INT(c1 + c2, 2);
    HXCHECK_EQ_INT(cpu.pc, 2);
    int c3 = hxe_avr_step(&cpu);                /* then the interrupt: 4 cycles */
    HXCHECK_EQ_INT(c3, 4);
    HXCHECK_EQ_INT(cpu.pc, 32);
    HXCHECK_EQ_INT(acked, 16);
    HXCHECK(!(cpu.sreg & HXE_SREG_I));
    hxe_avr_step(&cpu);                         /* LDI */
    hxe_avr_irq(&cpu, 16, true);                /* raised again inside the handler */
    hxe_avr_step(&cpu);                         /* RETI */
    HXCHECK(cpu.sreg & HXE_SREG_I);
    HXCHECK_EQ_INT(cpu.pc, 2);
    hxe_avr_step(&cpu);                         /* one instruction after RETI first */
    HXCHECK_EQ_INT(cpu.pc, 3);
    hxe_avr_step(&cpu);                         /* then the pending one again */
    HXCHECK_EQ_INT(cpu.pc, 32);
}

HXTEST(lowest_vector_first) {
    setup();
    w(SEI); w(NOP); w(BREAK);
    hxe_avr_irq(&cpu, 18, true);
    hxe_avr_irq(&cpu, 3, true);
    hxe_avr_step(&cpu); hxe_avr_step(&cpu); hxe_avr_step(&cpu);
    HXCHECK_EQ_INT(cpu.pc, 6);                  /* vector 3, two words each */
}

HXTEST(illegal_runs_as_nop) {
    setup();
    w(0xFFFF); ik(LDI, 16, 3); w(BREAK);        /* SBRS with bit 3 set isn't an instruction */
    HXCHECK_EQ_INT(run(), 2);
    HXCHECK_EQ_INT(cpu.r[16], 3);
}

HXTESTS_MAIN()
