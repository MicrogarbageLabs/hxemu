/* hxe_buzzer.h -- a piezo buzzer or small speaker on a pin (to ground
 * through a resistor or a transistor), the way tone() drives one.
 *
 * It records the pin's edges and turns them into sound: each output sample is
 * the pin's average level over the sample's span (so edges between samples
 * aren't lost or aliased harshly), centred and passed through a DC-blocking
 * high-pass as the piezo's own response does, so a pin left high is silence
 * after a click. With a sink attached it sends a block every block_frames
 * samples of simulated time (an event per block); without one it only keeps
 * the pitch, for tests and the window. */
#ifndef HXE_BUZZER_H
#define HXE_BUZZER_H

#include "core/hxe_audio.h"
#include "core/hxe_net.h"

#define HXE_BUZZER_BLOCK_MAX 1024

typedef struct hxe_buzzer {
    const char      *name;
    hxe_net         *net;
    hxe_net_listener lis;
    hxe_sched       *sched;
    hxe_event        ev;
    hxe_audio_sink   sink;
    uint32_t         rate;
    int              block;
    float            volume;
    int              level;             /* the pin now: 0 or 1 */
    hxe_time         t;                 /* rendered up to here */
    double           acc;               /* level-time accumulated in the current sample, in fs */
    hxe_time         sample_start;
    double           hp_x, hp_y;        /* the high-pass's state */
    float            buf[HXE_BUZZER_BLOCK_MAX];
    int              nbuf;
    hxe_time         buf_t0;
    hxe_time         last_rise, period; /* the pitch: time between rising edges */
    uint64_t         rises;
} hxe_buzzer;

void   hxe_buzzer_init(hxe_buzzer *b, const char *name, hxe_net *net, hxe_sched *s);
/* start sending sound to sink at rate (44100, 48000), block_frames a block */
void   hxe_buzzer_stream(hxe_buzzer *b, hxe_audio_sink sink, uint32_t rate, int block_frames);
/* render and send what's due up to now (at the end of a run) */
void   hxe_buzzer_flush(hxe_buzzer *b, hxe_time now);
/* the tone's frequency from the last full period, or 0 when it's silent (no
 * rising edge for 4 periods or 100 ms) */
double hxe_buzzer_freq(const hxe_buzzer *b, hxe_time now);

#endif
