/* hxe_audio.h -- the audio wire: blocks of sample frames, timestamped in
 * simulated time, from a producer (a buzzer on a pin, later a DAC, SAI, a
 * codec) to a sink (a WAV file, an hxmix stream). Samples are floats in
 * -1..1, interleaved by channel, at the producer's own rate. */
#ifndef HXE_AUDIO_H
#define HXE_AUDIO_H

#include "hxe_time.h"

#include <stdint.h>

typedef struct hxe_audio_sink {
    /* n frames of channels samples each, the first at simulated time t0 */
    void (*frames)(void *ctx, const float *s, int n, int channels, uint32_t rate, hxe_time t0);
    void  *ctx;
} hxe_audio_sink;

#endif
