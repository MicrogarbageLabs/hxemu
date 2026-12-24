/* hxe_sched.h -- the event queue and the machine's clock.
 *
 * Devices schedule what they know is coming ("this byte is shifted out at t",
 * "the timer overflows at t") instead of ticking every cycle. An hxe_event is
 * embedded in its owner (nothing is allocated per event); scheduling one that
 * is already pending moves it. Events fire in time order, and two at the same
 * time fire in the order they were scheduled.
 *
 * The CPU is the runner: it executes instructions up to the next event, and
 * the scheduler asks it for the exact time when a device needs "now" in the
 * middle of a batch (an MMIO access). A device that schedules an event earlier
 * than the end of the current batch shortens the batch, so the event lands at
 * the right cycle. */
#ifndef HXE_SCHED_H
#define HXE_SCHED_H

#include "hxe_time.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct hxe_sched hxe_sched;
typedef void (*hxe_event_fn)(void *ctx, hxe_time when);

typedef struct hxe_event {
    hxe_time     when;
    hxe_event_fn fn;
    void        *ctx;
    uint64_t     seq;        /* tie-break: order of scheduling */
    int          slot;       /* index in the heap, -1 when not pending */
} hxe_event;

/* what runs between events: a CPU, or anything else that advances time */
typedef struct hxe_runner {
    /* run until the runner's time reaches end (or it stops early: a
     * breakpoint, a halt); returns the time it reached */
    hxe_time (*run)(void *ctx, hxe_time start, hxe_time end);
    /* the exact time inside the current run, for devices touched mid-batch */
    hxe_time (*now)(void *ctx);
    /* an event was scheduled at t, earlier than the end of the run: stop by then */
    void     (*deadline)(void *ctx, hxe_time t);
    void      *ctx;
} hxe_runner;

struct hxe_sched {
    hxe_time    now;         /* time at the last point the scheduler had control */
    hxe_event **heap;
    int         n, cap;
    uint64_t    seq;
    hxe_runner *runner;      /* set while a runner is running */
    hxe_time    run_end;     /* the end of the runner's current batch */
    bool        stop;        /* hxe_sched_stop: leave hxe_sched_run early */
};

void     hxe_sched_init(hxe_sched *s);
void     hxe_sched_free(hxe_sched *s);

void     hxe_event_init(hxe_event *e, hxe_event_fn fn, void *ctx);
static inline bool hxe_event_pending(const hxe_event *e) { return e->slot >= 0; }

void     hxe_sched_at(hxe_sched *s, hxe_event *e, hxe_time when);   /* moves it if pending */
void     hxe_sched_cancel(hxe_sched *s, hxe_event *e);
hxe_time hxe_sched_next(const hxe_sched *s);                       /* HXE_NEVER when empty */

/* the exact current time: inside a runner's batch, the runner's own */
hxe_time hxe_sched_now(const hxe_sched *s);

/* run the machine until time end: the runner between events, the events at
 * their times. With no runner, time jumps from event to event. Returns the
 * time reached (end, or earlier after hxe_sched_stop). */
hxe_time hxe_sched_run(hxe_sched *s, hxe_runner *r, hxe_time end);
void     hxe_sched_stop(hxe_sched *s);

#endif
