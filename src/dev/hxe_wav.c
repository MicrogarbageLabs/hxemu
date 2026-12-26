/* hxe_wav.c */
#include "hxe_wav.h"

#include <string.h>

static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }

static void header(hxe_wav *w, uint8_t h[44]) {
    uint32_t data = (uint32_t)(w->frames * (uint64_t)w->channels * 2);
    memcpy(h, "RIFF", 4); put32(h + 4, 36 + data); memcpy(h + 8, "WAVEfmt ", 8);
    put32(h + 16, 16); put16(h + 20, 1); put16(h + 22, (uint16_t)w->channels);
    put32(h + 24, w->rate); put32(h + 28, w->rate * (uint32_t)w->channels * 2);
    put16(h + 32, (uint16_t)(w->channels * 2)); put16(h + 34, 16);
    memcpy(h + 36, "data", 4); put32(h + 40, data);
}

int hxe_wav_open(hxe_wav *w, const char *path) {
    memset(w, 0, sizeof *w);
    w->f = fopen(path, "wb");
    if (!w->f) return -1;
    uint8_t h[44] = { 0 };
    if (fwrite(h, 1, 44, w->f) != 44) w->error = 1;    /* filled in at close */
    return 0;
}

static void frames(void *ctx, const float *s, int n, int channels, uint32_t rate, hxe_time t0) {
    (void)t0;
    hxe_wav *w = ctx;
    if (!w->f) return;
    if (!w->rate) { w->rate = rate; w->channels = channels; }
    if (rate != w->rate || channels != w->channels) { w->error = 1; return; }
    for (int i = 0; i < n * channels; i++) {
        float v = s[i];
        if (v > 1.0f) v = 1.0f;
        if (v < -1.0f) v = -1.0f;
        int16_t q = (int16_t)(v * 32767.0f);
        uint8_t b[2];
        put16(b, (uint16_t)q);
        if (fwrite(b, 1, 2, w->f) != 2) w->error = 1;
    }
    w->frames += (uint64_t)n;
}

hxe_audio_sink hxe_wav_sink(hxe_wav *w) { return (hxe_audio_sink){ frames, w }; }

int hxe_wav_close(hxe_wav *w) {
    if (!w->f) return -1;
    if (!w->rate) { w->rate = 48000; w->channels = 1; }
    uint8_t h[44];
    header(w, h);
    if (fseek(w->f, 0, SEEK_SET) || fwrite(h, 1, 44, w->f) != 44) w->error = 1;
    if (fclose(w->f)) w->error = 1;
    w->f = NULL;
    return w->error ? -1 : 0;
}
