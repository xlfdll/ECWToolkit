/*
 * ECW voice setup - what the AudioPCI synth does on a note-on, up to the
 * point where a voice starts playing: instrument selection, layers, sample
 * selection and pitch. Reproduces the driver functions EGS_get_program,
 * EGS_key_down, EGS_setup, get_wave_ptr and pitch_to_freq (docs/SYNTH.md).
 *
 * Pitch values are in 1/256 semitone, as in the driver.
 */

#ifndef ECW_VOICE_H
#define ECW_VOICE_H

#include "ecw.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The synth's output rate. At pitch 0 a sample plays one frame per output frame. */
#define ECW_OUTPUT_RATE   22050

/* Added to every voice's pitch together with the sample's tune (driver constant). */
#define ECW_PITCH_OFFSET  0x531

#define ECW_PITCH_MAX     0x47FF   /* pitch_to_freq clamps to +/- this */

typedef struct {
    unsigned  instrument;   /* sample instrument that plays (after regions) */
    unsigned  slot;         /* layer slot used: 0 or 1 */
    ecw_layer layer;
    unsigned  patch;
    unsigned  sample;       /* sample header, ECW_NONE if none */
    int       base_pitch;   /* key scaling + layer tune */
    int       sample_note;  /* note used to choose the sample */
    int       pitch;        /* base_pitch + sample tune + ECW_PITCH_OFFSET (16-bit wrap) */
    uint32_t  increment;    /* frames per output frame, 16.16 fixed point, before bend/LFO/envelopes */
} ecw_voice_setup;

/*
 * Voices started by a note-on: 0, 1 or 2 (stereo instruments). drum selects
 * the drum path; the driver uses it for MIDI channel 10, and for any channel
 * whose bank is 100. For drums, program selects the drum kit.
 */
unsigned ecw_note_on(const ecw_bank *bank, int drum, unsigned midi_bank, unsigned program,
                     unsigned key, unsigned velocity, ecw_voice_setup voices[2]);

/* Driver pitch_to_freq: 2048 * 2^(pitch / 3072), pitch clamped to +/-ECW_PITCH_MAX. */
uint32_t ecw_pitch_to_freq(int pitch);

/* Voice increment for a pitch: frames per output frame in 16.16 fixed point. */
uint32_t ecw_pitch_increment(int pitch);

#ifdef __cplusplus
}
#endif

#endif /* ECW_VOICE_H */
