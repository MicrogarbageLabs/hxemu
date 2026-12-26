/* hxe_net.c -- resolving a net's drivers and telling its listeners. */
#include "hxe_net.h"
#include "hxe_log.h"

void hxe_net_init(hxe_net *n, const char *name, hxe_sched *s) {
    *n = (hxe_net){ .name = name, .sched = s, .level = HXE_LVL_Z };
}

void hxe_net_attach(hxe_net *n, hxe_net_drv *d) {
    *d = (hxe_net_drv){ .net = n, .d = HXE_DRIVE_Z, .next = n->drivers };
    n->drivers = d;
}

void hxe_net_listen(hxe_net *n, hxe_net_listener *l, hxe_net_fn fn, void *ctx) {
    *l = (hxe_net_listener){ .fn = fn, .ctx = ctx, .next = n->listeners };
    n->listeners = l;
}

static hxe_level resolve(hxe_net *n) {
    int strong0 = 0, strong1 = 0, pull0 = 0, pull1 = 0;
    for (hxe_net_drv *d = n->drivers; d; d = d->next) {
        switch (d->d) {
        case HXE_DRIVE_0: strong0++; break;
        case HXE_DRIVE_1: strong1++; break;
        case HXE_PULL_0:  pull0++; break;
        case HXE_PULL_1:  pull1++; break;
        default: break;
        }
    }
    if (strong0 && strong1) {
        if (!n->shorted_reported) {
            hxe_log(HXE_WARN, "net %s: driven to 0 and 1 at once (a short)", n->name ? n->name : "?");
            n->shorted_reported = true;
        }
        return HXE_LVL_X;
    }
    if (strong0) return HXE_LVL_0;
    if (strong1) return HXE_LVL_1;
    if (pull0 && pull1) return HXE_LVL_X;
    if (pull0) return HXE_LVL_0;
    if (pull1) return HXE_LVL_1;
    return HXE_LVL_Z;
}

void hxe_net_drive(hxe_net_drv *d, hxe_drive v) {
    if (d->d == v) return;
    d->d = v;
    hxe_net *n = d->net;
    hxe_level l = resolve(n);
    if (l == n->level) return;
    n->level = l;
    hxe_time t = n->sched ? hxe_sched_now(n->sched) : 0;
    for (hxe_net_listener *li = n->listeners; li; li = li->next) li->fn(li->ctx, n, l, t);
}

hxe_level hxe_net_level(const hxe_net *n) { return n->level; }

const char *hxe_level_name(hxe_level l) {
    static const char *names[] = { "0", "1", "Z", "X" };
    return l <= HXE_LVL_X ? names[l] : "?";
}

bool hxe_net_strong(const hxe_net *n) {
    for (const hxe_net_drv *d = n->drivers; d; d = d->next)
        if (d->d == HXE_DRIVE_0 || d->d == HXE_DRIVE_1) return true;
    return false;
}
