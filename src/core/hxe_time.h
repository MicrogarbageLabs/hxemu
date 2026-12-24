/* hxe_time.h -- simulated time: one clock for the whole machine, counted in
 * femtoseconds in 64 bits (about 5 hours before it wraps). Every device
 * converts from its own clock: a 16 MHz CPU's cycle is 62,500,000 fs exactly. */
#ifndef HXE_TIME_H
#define HXE_TIME_H

#include <stdint.h>

typedef uint64_t hxe_time;

#define HXE_FS_PER_S   1000000000000000ULL
#define HXE_FS(n)      ((hxe_time)(n))
#define HXE_PS(n)      ((hxe_time)(n) * 1000ULL)
#define HXE_NS(n)      ((hxe_time)(n) * 1000000ULL)
#define HXE_US(n)      ((hxe_time)(n) * 1000000000ULL)
#define HXE_MS(n)      ((hxe_time)(n) * 1000000000000ULL)
#define HXE_S(n)       ((hxe_time)(n) * HXE_FS_PER_S)
#define HXE_NEVER      UINT64_MAX

/* the period of a clock of hz, rounded to the femtosecond (exact for any
 * frequency that divides 10^15, which covers the usual crystals' multiples
 * of 1 MHz; 14.7456 MHz is off by 0.3 fs a cycle, 2e-8 of the period) */
static inline hxe_time hxe_period(uint64_t hz) { return hz ? HXE_FS_PER_S / hz : HXE_NEVER; }

static inline double hxe_seconds(hxe_time t) { return (double)t / (double)HXE_FS_PER_S; }

#endif
