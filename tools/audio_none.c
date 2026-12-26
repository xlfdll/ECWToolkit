/*
 * audio_none - used where no audio backend is compiled in. The player can
 * still write raw PCM to standard output (-o -) for another program to play.
 */

#include "audio.h"

audio_out *audio_open(const char *device, unsigned rate, unsigned latency_ms, char *err, size_t errsz)
{
    (void)device;
    (void)rate;
    (void)latency_ms;
    snprintf(err, errsz, "this build has no audio output; use -o - and pipe the sound into a player");
    return NULL;
}

int audio_write(audio_out *a, const int16_t *frames, size_t count)
{
    (void)a;
    (void)frames;
    (void)count;
    return 0;
}

void audio_drain(audio_out *a) { (void)a; }
void audio_close(audio_out *a) { (void)a; }

const char *audio_backend(void) { return "none"; }

void audio_list(FILE *f)
{
    fprintf(f, "No audio output in this build (use -o -).\n");
}
