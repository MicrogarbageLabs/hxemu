/* hxe_led.c */
#include "hxe_led.h"

#define DIM_WEIGHT 20       /* a pulled-up LED: about 0.1 mA against 2 mA or more */

static hxe_led_state state_of(const hxe_led *l) {
    hxe_level lv = hxe_net_level(l->net);
    hxe_level want = l->active_low ? HXE_LVL_0 : HXE_LVL_1;
    if (lv != want) return HXE_LED_OFF;
    return hxe_net_strong(l->net) ? HXE_LED_ON : HXE_LED_DIM;
}

static hxe_time weight(hxe_led_state s, hxe_time d) {
    return s == HXE_LED_ON ? d : s == HXE_LED_DIM ? d / DIM_WEIGHT : 0;
}

static void on_net(void *ctx, hxe_net *n, hxe_level lvl, hxe_time t) {
    (void)n; (void)lvl;
    hxe_led *l = ctx;
    hxe_led_state s = state_of(l);
    if (s == l->state) return;
    l->lit += weight(l->state, t - l->since);
    l->state = s;
    l->since = t;
    l->changes++;
    if (l->on_change) l->on_change(l->on_change_ctx, l, t);
}

void hxe_led_init(hxe_led *l, const char *name, hxe_net *net, bool active_low) {
    *l = (hxe_led){ .name = name, .net = net, .active_low = active_low };
    hxe_time now = net->sched ? hxe_sched_now(net->sched) : 0;
    l->since = l->from = now;
    l->state = state_of(l);
    hxe_net_listen(net, &l->lis, on_net, l);
}

hxe_led_state hxe_led_get(const hxe_led *l) { return l->state; }

double hxe_led_take(hxe_led *l, hxe_time now) {
    hxe_time lit = l->lit + weight(l->state, now - l->since);
    hxe_time span = now - l->from;
    l->lit = 0;
    l->since = l->from = now;
    if (!span) return l->state == HXE_LED_ON ? 1.0 : l->state == HXE_LED_DIM ? 1.0 / DIM_WEIGHT : 0.0;
    return (double)lit / (double)span;
}
