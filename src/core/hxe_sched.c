/* hxe_sched.c -- a binary heap of events ordered by (when, seq). */
#include "hxe_sched.h"

#include <stdlib.h>

void hxe_sched_init(hxe_sched *s) {
    *s = (hxe_sched){ 0 };
}

void hxe_sched_free(hxe_sched *s) {
    for (int i = 0; i < s->n; i++) s->heap[i]->slot = -1;
    free(s->heap);
    *s = (hxe_sched){ 0 };
}

void hxe_event_init(hxe_event *e, hxe_event_fn fn, void *ctx) {
    *e = (hxe_event){ .fn = fn, .ctx = ctx, .slot = -1 };
}

static bool before(const hxe_event *a, const hxe_event *b) {
    return a->when < b->when || (a->when == b->when && a->seq < b->seq);
}

static void put(hxe_sched *s, int i, hxe_event *e) { s->heap[i] = e; e->slot = i; }

static void up(hxe_sched *s, int i) {
    hxe_event *e = s->heap[i];
    while (i > 0) {
        int p = (i - 1) / 2;
        if (!before(e, s->heap[p])) break;
        put(s, i, s->heap[p]);
        i = p;
    }
    put(s, i, e);
}

static void down(hxe_sched *s, int i) {
    hxe_event *e = s->heap[i];
    for (;;) {
        int c = 2 * i + 1;
        if (c >= s->n) break;
        if (c + 1 < s->n && before(s->heap[c + 1], s->heap[c])) c++;
        if (!before(s->heap[c], e)) break;
        put(s, i, s->heap[c]);
        i = c;
    }
    put(s, i, e);
}

static void remove_at(hxe_sched *s, int i) {
    hxe_event *e = s->heap[i];
    e->slot = -1;
    s->n--;
    if (i == s->n) return;
    put(s, i, s->heap[s->n]);
    if (i > 0 && before(s->heap[i], s->heap[(i - 1) / 2])) up(s, i);
    else down(s, i);
}

void hxe_sched_cancel(hxe_sched *s, hxe_event *e) {
    if (e->slot >= 0) remove_at(s, e->slot);
}

void hxe_sched_at(hxe_sched *s, hxe_event *e, hxe_time when) {
    hxe_sched_cancel(s, e);
    if (s->n == s->cap) {
        s->cap = s->cap ? s->cap * 2 : 64;
        s->heap = realloc(s->heap, (size_t)s->cap * sizeof *s->heap);
        if (!s->heap) abort();
    }
    e->when = when;
    e->seq = s->seq++;
    put(s, s->n, e);
    up(s, s->n++);
    if (s->runner && when < s->run_end) {
        s->run_end = when;
        s->runner->deadline(s->runner->ctx, when);
    }
}

hxe_time hxe_sched_next(const hxe_sched *s) {
    return s->n ? s->heap[0]->when : HXE_NEVER;
}

hxe_time hxe_sched_now(const hxe_sched *s) {
    return s->runner ? s->runner->now(s->runner->ctx) : s->now;
}

void hxe_sched_stop(hxe_sched *s) {
    s->stop = true;
    if (s->runner) s->runner->deadline(s->runner->ctx, 0);
}

hxe_time hxe_sched_run(hxe_sched *s, hxe_runner *r, hxe_time end) {
    s->stop = false;
    while (!s->stop && s->now < end) {
        /* the events due now; one may schedule more for now, which run too */
        while (s->n && s->heap[0]->when <= s->now) {
            hxe_event *e = s->heap[0];
            remove_at(s, 0);
            e->fn(e->ctx, e->when);
            if (s->stop) return s->now;
        }
        hxe_time next = hxe_sched_next(s);
        if (next > end) next = end;
        if (next <= s->now) continue;
        if (r) {
            s->runner = r;
            s->run_end = next;
            hxe_time reached = r->run(r->ctx, s->now, next);
            s->runner = NULL;
            /* a runner finishes whole instructions, so it may pass the
             * deadline by part of one; events then fire a little late, with
             * their own times, and never in the past */
            if (reached > s->now) s->now = reached;
            if (reached < next && !s->stop && reached < s->run_end) return s->now;   /* it stopped itself */
        } else {
            s->now = next;
        }
    }
    return s->now;
}
