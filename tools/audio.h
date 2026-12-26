/*
 * audio - minimal blocking PCM output for the player.
 *
 * One backend is compiled in: audio_winmm.c (Windows), audio_alsa.c (Linux,
 * with ECW_HAVE_ALSA), or audio_none.c (no device output; the player can
 * still write raw PCM to standard output).
 */

#ifndef ECW_AUDIO_H
#define ECW_AUDIO_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

typedef struct audio_out audio_out;

/* Opens a 16-bit stereo output at the given rate. device is backend specific
 * (NULL = the default device). latency_ms is the total amount of audio
 * buffered ahead. Returns NULL and writes a message to err on failure. */
audio_out *audio_open(const char *device, unsigned rate, unsigned latency_ms, char *err, size_t errsz);

/* Queues interleaved stereo frames, blocking while the buffers are full.
 * Returns 0 on a device error. */
int audio_write(audio_out *a, const int16_t *frames, size_t count);

/* Waits until everything queued has been played. */
void audio_drain(audio_out *a);

/* Stops immediately and closes the device. */
void audio_close(audio_out *a);

/* Name of the compiled-in backend, and a list of its devices. */
const char *audio_backend(void);
void audio_list(FILE *f);

#endif /* ECW_AUDIO_H */
