/* hxe_wav.h -- an audio sink that writes a WAV file (16-bit PCM), for
 * hxemu-run and CI: the sound a run made, to listen to or compare. The
 * format comes from the first block; the header's lengths are filled in by
 * hxe_wav_close. */
#ifndef HXE_WAV_H
#define HXE_WAV_H

#include "core/hxe_audio.h"

#include <stdio.h>

typedef struct hxe_wav {
    FILE    *f;
    uint32_t rate;
    int      channels;
    uint64_t frames;
    int      error;
} hxe_wav;

int  hxe_wav_open(hxe_wav *w, const char *path);   /* 0, or -1 (errno) */
hxe_audio_sink hxe_wav_sink(hxe_wav *w);
int  hxe_wav_close(hxe_wav *w);                     /* 0, or -1 if anything failed */

#endif
