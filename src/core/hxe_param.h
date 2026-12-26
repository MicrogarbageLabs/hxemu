/* hxe_param.h -- a quantity that changes over simulated time: a constant, a
 * linear ramp to a new value that then holds, or a sine wave. A device's
 * input (a sensor's temperature, a voltage on an ADC pin) points at one, and
 * a stimulus file sets it. */
#ifndef HXE_PARAM_H
#define HXE_PARAM_H

#include "hxe_time.h"

#include <math.h>

typedef enum { HXE_PARAM_CONST, HXE_PARAM_RAMP, HXE_PARAM_SINE } hxe_param_kind;

typedef struct hxe_param {
    hxe_param_kind kind;
    double   v;              /* CONST: the value; RAMP: where it ends; SINE: the centre */
    double   v0;             /* RAMP: where it starts */
    double   amp, hz;        /* SINE */
    hxe_time t0, t1;         /* RAMP: from t0 to t1; SINE: phase zero at t0 */
} hxe_param;

static inline double hxe_param_at(const hxe_param *p, hxe_time t) {
    switch (p->kind) {
    case HXE_PARAM_RAMP:
        if (t >= p->t1 || p->t1 <= p->t0) return p->v;
        if (t <= p->t0) return p->v0;
        return p->v0 + (p->v - p->v0) * ((double)(t - p->t0) / (double)(p->t1 - p->t0));
    case HXE_PARAM_SINE:
        return p->v + p->amp * sin(2.0 * 3.14159265358979323846 * p->hz * hxe_seconds(t >= p->t0 ? t - p->t0 : 0));
    default:
        return p->v;
    }
}

/* for the hxe_analog_fn and hxe_env_fn hooks: ctx is the hxe_param */
static inline double hxe_param_fn(void *ctx, hxe_time t) { return hxe_param_at((const hxe_param *)ctx, t); }

static inline void hxe_param_set(hxe_param *p, double v) { p->kind = HXE_PARAM_CONST; p->v = v; }

#endif
