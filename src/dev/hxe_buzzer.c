/* hxe_buzzer.c */
#include "hxe_buzzer.h"

static hxe_time sample_len(const hxe_buzzer *b) { return HXE_FS_PER_S / b->rate; }

static void emit(hxe_buzzer *b, double avg) {
    /* centre, then a one-pole high-pass at about 20 Hz */
    double x = (avg - 0.5) * 2.0;
    double a = 1.0 / (1.0 + 2.0 * 3.14159265358979 * 20.0 / b->rate);
    double y = a * (b->hp_y + x - b->hp_x);
    b->hp_x = x;
    b->hp_y = y;
    if (b->nbuf == 0) b->buf_t0 = b->sample_start;
    b->buf[b->nbuf++] = (float)(y * b->volume);
    if (b->nbuf == b->block) {
        if (b->sink.frames) b->sink.frames(b->sink.ctx, b->buf, b->nbuf, 1, b->rate, b->buf_t0);
        b->nbuf = 0;
    }
}

/* render from b->t to t with the pin at b->level */
static void render(hxe_buzzer *b, hxe_time t) {
    if (!b->rate) { b->t = t; return; }
    hxe_time len = sample_len(b);
    while (b->t < t) {
        hxe_time end = b->sample_start + len;
        hxe_time upto = t < end ? t : end;
        if (b->level) b->acc += (double)(upto - b->t);
        b->t = upto;
        if (upto == end) {
            emit(b, b->acc / (double)len);
            b->acc = 0;
            b->sample_start = end;
        }
    }
}

static void on_net(void *ctx, hxe_net *n, hxe_level lvl, hxe_time t) {
    (void)n;
    hxe_buzzer *b = ctx;
    int v = lvl == HXE_LVL_1;
    if (v == b->level) return;
    render(b, t);
    b->level = v;
    if (v) {
        if (b->rises) b->period = t - b->last_rise;
        b->last_rise = t;
        b->rises++;
    }
}

static void on_block(void *ctx, hxe_time when) {
    hxe_buzzer *b = ctx;
    render(b, when);
    hxe_sched_at(b->sched, &b->ev, when + sample_len(b) * (hxe_time)b->block);
}

void hxe_buzzer_init(hxe_buzzer *b, const char *name, hxe_net *net, hxe_sched *s) {
    *b = (hxe_buzzer){ .name = name, .net = net, .sched = s, .volume = 0.5f };
    b->level = hxe_net_level(net) == HXE_LVL_1;
    hxe_event_init(&b->ev, on_block, b);
    hxe_net_listen(net, &b->lis, on_net, b);
}

void hxe_buzzer_stream(hxe_buzzer *b, hxe_audio_sink sink, uint32_t rate, int block_frames) {
    if (block_frames < 1) block_frames = 1;
    if (block_frames > HXE_BUZZER_BLOCK_MAX) block_frames = HXE_BUZZER_BLOCK_MAX;
    hxe_time now = hxe_sched_now(b->sched);
    b->sink = sink;
    b->rate = rate;
    b->block = block_frames;
    b->t = b->sample_start = now;
    b->acc = 0;
    b->nbuf = 0;
    hxe_sched_at(b->sched, &b->ev, now + sample_len(b) * (hxe_time)block_frames);
}

void hxe_buzzer_flush(hxe_buzzer *b, hxe_time now) {
    render(b, now);
    if (b->nbuf && b->sink.frames) b->sink.frames(b->sink.ctx, b->buf, b->nbuf, 1, b->rate, b->buf_t0);
    b->nbuf = 0;
}

double hxe_buzzer_freq(const hxe_buzzer *b, hxe_time now) {
    if (b->rises < 2 || !b->period) return 0.0;
    hxe_time quiet = now - b->last_rise;
    if (quiet > 4 * b->period || quiet > HXE_MS(100)) return 0.0;
    return (double)HXE_FS_PER_S / (double)b->period;
}
