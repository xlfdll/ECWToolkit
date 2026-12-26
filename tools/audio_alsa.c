/*
 * audio_alsa - PCM output through ALSA (Linux). Build with ECW_HAVE_ALSA and
 * link with -lasound.
 */

/* ALSA's headers use POSIX types that strict -std=c99 hides. */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include <alsa/asoundlib.h>
#include <stdlib.h>
#include <string.h>

#include "audio.h"

struct audio_out {
    snd_pcm_t *pcm;
};

audio_out *audio_open(const char *device, unsigned rate, unsigned latency_ms, char *err, size_t errsz)
{
    audio_out *a = (audio_out *)calloc(1, sizeof(*a));
    int r;
    if (!a) { snprintf(err, errsz, "out of memory"); return NULL; }
    if (!device) device = "default";
    r = snd_pcm_open(&a->pcm, device, SND_PCM_STREAM_PLAYBACK, 0);
    if (r < 0) {
        snprintf(err, errsz, "cannot open ALSA device %s: %s", device, snd_strerror(r));
        free(a);
        return NULL;
    }
    /* S16 is the host's byte order, which is what the synth produces. The
     * synth's 22050 Hz is resampled by ALSA if the device cannot run at it. */
    r = snd_pcm_set_params(a->pcm, SND_PCM_FORMAT_S16, SND_PCM_ACCESS_RW_INTERLEAVED, 2, rate, 1,
                           latency_ms * 1000u);
    if (r < 0) {
        snprintf(err, errsz, "cannot set up ALSA device %s: %s", device, snd_strerror(r));
        snd_pcm_close(a->pcm);
        free(a);
        return NULL;
    }
    return a;
}

int audio_write(audio_out *a, const int16_t *frames, size_t count)
{
    while (count) {
        snd_pcm_sframes_t n = snd_pcm_writei(a->pcm, frames, count);
        if (n < 0) {
            n = snd_pcm_recover(a->pcm, (int)n, 1);    /* underrun or suspend */
            if (n < 0) return 0;
            continue;
        }
        frames += (size_t)n * 2;
        count -= (size_t)n;
    }
    return 1;
}

void audio_drain(audio_out *a)
{
    snd_pcm_drain(a->pcm);
}

void audio_close(audio_out *a)
{
    if (!a) return;
    snd_pcm_drop(a->pcm);
    snd_pcm_close(a->pcm);
    free(a);
}

const char *audio_backend(void) { return "ALSA"; }

void audio_list(FILE *f)
{
    void **hints, **h;
    fprintf(f, "ALSA output devices (-d NAME; default: \"default\"):\n");
    if (snd_device_name_hint(-1, "pcm", &hints) < 0) {
        fprintf(f, "  (cannot list; see aplay -L)\n");
        return;
    }
    for (h = hints; *h; h++) {
        char *name = snd_device_name_get_hint(*h, "NAME");
        char *io = snd_device_name_get_hint(*h, "IOID");
        if (name && (!io || strcmp(io, "Output") == 0)) fprintf(f, "  %s\n", name);
        free(name);
        free(io);
    }
    snd_device_name_free_hint(hints);
}
