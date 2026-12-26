/* hxe_net.h -- pins and the wires between them.
 *
 * A net is one electrical node: a chip's pin, an LED's anode, a button's
 * contact. Each thing attached to it may drive it (strongly to 0 or 1, or
 * weakly through a pull-up or pull-down) or leave it floating, and may listen
 * for its changes. The net's level is resolved from its drivers: a strong
 * drive wins over a pull; two strong drives that disagree are a short (X,
 * reported once); nothing driving it leaves it floating (Z).
 *
 * Listeners are told of each change with its simulated time. */
#ifndef HXE_NET_H
#define HXE_NET_H

#include "hxe_sched.h"

typedef enum { HXE_DRIVE_Z, HXE_DRIVE_0, HXE_DRIVE_1, HXE_PULL_0, HXE_PULL_1 } hxe_drive;
typedef enum { HXE_LVL_0, HXE_LVL_1, HXE_LVL_Z, HXE_LVL_X } hxe_level;

typedef struct hxe_net hxe_net;
typedef void (*hxe_net_fn)(void *ctx, hxe_net *n, hxe_level lvl, hxe_time t);

typedef struct hxe_net_drv {
    hxe_net            *net;
    hxe_drive           d;
    struct hxe_net_drv *next;
} hxe_net_drv;

typedef struct hxe_net_listener {
    hxe_net_fn               fn;
    void                    *ctx;
    struct hxe_net_listener *next;
} hxe_net_listener;

struct hxe_net {
    const char       *name;
    hxe_sched        *sched;
    hxe_level         level;
    hxe_net_drv      *drivers;
    hxe_net_listener *listeners;
    bool              shorted_reported;
};

void      hxe_net_init(hxe_net *n, const char *name, hxe_sched *s);
void      hxe_net_attach(hxe_net *n, hxe_net_drv *d);              /* starts at Z */
void      hxe_net_listen(hxe_net *n, hxe_net_listener *l, hxe_net_fn fn, void *ctx);
void      hxe_net_drive(hxe_net_drv *d, hxe_drive v);               /* resolves and notifies */
hxe_level hxe_net_level(const hxe_net *n);
/* what a digital input reads: 1 for 1, 0 otherwise (a floating input reads 0) */
static inline int hxe_net_bit(const hxe_net *n) { return n->level == HXE_LVL_1; }
/* whether something drives the net strongly (an output), not only a pull-up or pull-down */
bool      hxe_net_strong(const hxe_net *n);
const char *hxe_level_name(hxe_level l);

#endif
