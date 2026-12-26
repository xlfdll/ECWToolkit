/*
 * ECW synth - a MIDI synthesizer that plays an ECW bank the way the
 * AudioPCI driver does: same voice setup, envelopes, LFO, volume and pan
 * math, and the same 22050 Hz mixer with 256-frame control blocks.
 * See docs/SYNTH.md. Reverb and chorus are the driver's own, bit for bit.
 *
 * Usage: create a synth for an open bank, send it MIDI messages, and pull
 * stereo frames with ecw_synth_render. Messages take effect at the start of
 * the next 256-frame block, as in the driver.
 */

#ifndef ECW_SYNTH_H
#define ECW_SYNTH_H

#include <stddef.h>
#include "ecw.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ECW_SYNTH_RATE    22050   /* output frames per second */
#define ECW_SYNTH_BLOCK   256     /* frames per control block (about 11.6 ms) */
#define ECW_SYNTH_VOICES  128     /* voice slots in the driver */

typedef struct ecw_synth ecw_synth;

/* The bank must stay open while the synth exists. Returns NULL if out of memory. */
ecw_synth *ecw_synth_new(const ecw_bank *bank);
void ecw_synth_free(ecw_synth *synth);

/* Silences everything and resets all channels to their power-on state. */
void ecw_synth_reset(ecw_synth *synth);

/* One short MIDI message (status byte and up to two data bytes). Running
 * status is not handled here; system messages are ignored. */
void ecw_synth_midi(ecw_synth *synth, unsigned status, unsigned data1, unsigned data2);

/* Writes frames of interleaved stereo 16-bit audio at ECW_SYNTH_RATE. */
void ecw_synth_render(ecw_synth *synth, int16_t *out, size_t frames);

/* The driver's synth effects, applied to the whole synth output:
 * chorus 0 off, 1 or 3 = (dry + chorus) / 2, 2 = dry + chorus;
 * reverb 0 off, 1-3 = reverb input level (each step +6 dB).
 * Both are off after ecw_synth_new. */
void ecw_synth_set_effects(ecw_synth *synth, int chorus, int reverb);

/* Voices currently allocated. */
unsigned ecw_synth_active_voices(const ecw_synth *synth);

#ifdef __cplusplus
}
#endif

#endif /* ECW_SYNTH_H */
