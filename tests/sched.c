/* tests/sched.c -- the event queue: time order, ties in scheduling order,
 * moving and cancelling, events that schedule events, and a runner whose
 * batches are cut short by an event scheduled inside them. hxci tests. */
#define HXTESTS_IMPLEMENTATION
#define HXTESTS_SUITE "sched"
#include "hxtests.h"
#include "core/hxe_sched.h"

#include <string.h>

static char order[64];
static int norder;
static hxe_time fired_at[64];

static void mark(void *ctx, hxe_time when) {
    fired_at[norder] = when;
    order[norder++] = *(const char *)ctx;
    order[norder] = 0;
}

static void reset(void) { norder = 0; order[0] = 0; }

HXTEST(time_order) {
    hxe_sched s; hxe_sched_init(&s); reset();
    hxe_event a, b, c, d;
    hxe_event_init(&a, mark, "a"); hxe_event_init(&b, mark, "b");
    hxe_event_init(&c, mark, "c"); hxe_event_init(&d, mark, "d");
    hxe_sched_at(&s, &c, 30); hxe_sched_at(&s, &a, 10); hxe_sched_at(&s, &d, 40); hxe_sched_at(&s, &b, 20);
    hxe_sched_run(&s, NULL, 100);
    HXCHECK_EQ_STR(order, "abcd");
    HXCHECK_EQ_INT((int)fired_at[2], 30);
    HXCHECK_EQ_INT((int)s.now, 100);
    hxe_sched_free(&s);
}

HXTEST(ties_in_scheduling_order) {
    hxe_sched s; hxe_sched_init(&s); reset();
    hxe_event e[6];
    const char *names = "uvwxyz";
    for (int i = 0; i < 6; i++) { hxe_event_init(&e[i], mark, (void *)(names + i)); hxe_sched_at(&s, &e[i], 50); }
    hxe_sched_run(&s, NULL, 60);
    HXCHECK_EQ_STR(order, "uvwxyz");
    hxe_sched_free(&s);
}

HXTEST(move_and_cancel) {
    hxe_sched s; hxe_sched_init(&s); reset();
    hxe_event a, b, c;
    hxe_event_init(&a, mark, "a"); hxe_event_init(&b, mark, "b"); hxe_event_init(&c, mark, "c");
    hxe_sched_at(&s, &a, 10); hxe_sched_at(&s, &b, 20); hxe_sched_at(&s, &c, 30);
    hxe_sched_at(&s, &a, 25);          /* moved past b */
    hxe_sched_cancel(&s, &c);
    HXCHECK(!hxe_event_pending(&c));
    HXCHECK(hxe_event_pending(&a));
    hxe_sched_run(&s, NULL, 100);
    HXCHECK_EQ_STR(order, "ba");
    HXCHECK(!hxe_event_pending(&a));
    hxe_sched_free(&s);
}

/* an event that reschedules itself: a periodic tick, never drifting */
static hxe_sched *tick_sched;
static hxe_event tick_ev;
static int ticks;
static void tick(void *ctx, hxe_time when) {
    (void)ctx;
    ticks++;
    hxe_sched_at(tick_sched, &tick_ev, when + 7);
}

HXTEST(periodic) {
    hxe_sched s; hxe_sched_init(&s);
    tick_sched = &s; ticks = 0;
    hxe_event_init(&tick_ev, tick, NULL);
    hxe_sched_at(&s, &tick_ev, 7);
    hxe_sched_run(&s, NULL, 701);    /* an event at the end time fires in the next run */
    HXCHECK_EQ_INT(ticks, 100);        /* 7, 14, ... 700 */
    hxe_sched_free(&s);
}

HXTEST(heap_stress) {
    hxe_sched s; hxe_sched_init(&s);
    static hxe_event ev[500];
    static hxe_time seen[500];
    static int nseen;
    nseen = 0;
    uint32_t x = 12345;
    for (int i = 0; i < 500; i++) {
        hxe_event_init(&ev[i], NULL, NULL);
        x = x * 1103515245u + 12345u;
        hxe_sched_at(&s, &ev[i], 1 + (x >> 16) % 1000);
    }
    for (int i = 0; i < 500; i += 3) hxe_sched_cancel(&s, &ev[i]);
    hxe_time last = 0;
    int ok = 1;
    while (s.n) {
        hxe_event *e = s.heap[0];
        hxe_sched_cancel(&s, e);
        if (e->when < last) ok = 0;
        last = e->when;
        seen[nseen++] = e->when;
    }
    HXCHECK(ok);
    HXCHECK_EQ_INT(nseen, 500 - 167);
    hxe_sched_free(&s);
}

/* a runner that counts "cycles" of 10 fs and stops at its deadline */
typedef struct { hxe_time t, deadline; hxe_sched *s; int batches; } fake_cpu;
static hxe_time fake_run(void *ctx, hxe_time start, hxe_time end) {
    fake_cpu *c = ctx;
    c->t = start; c->deadline = end; c->batches++;
    while (c->t < c->deadline) c->t += 10;
    return c->t;
}
static hxe_time fake_now(void *ctx) { return ((fake_cpu *)ctx)->t; }
static void fake_deadline(void *ctx, hxe_time t) { fake_cpu *c = ctx; if (t < c->deadline) c->deadline = t; }

HXTEST(runner_batches) {
    hxe_sched s; hxe_sched_init(&s); reset();
    fake_cpu cpu = { .s = &s };
    hxe_runner r = { fake_run, fake_now, fake_deadline, &cpu };
    hxe_event a;
    hxe_event_init(&a, mark, "a");
    hxe_sched_at(&s, &a, 55);
    hxe_sched_run(&s, &r, 200);
    HXCHECK_EQ_STR(order, "a");
    HXCHECK_EQ_INT((int)fired_at[0], 55);      /* its own time, though the CPU passed it at 60 */
    HXCHECK_EQ_INT((int)s.now, 200);
    HXCHECK_EQ_INT(cpu.batches, 2);
    hxe_sched_free(&s);
}

HXTESTS_MAIN()
