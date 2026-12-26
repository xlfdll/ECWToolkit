/*
 * ECW voice setup. Addresses refer to the NT 4.0 Alpha driver eapci40.sys
 * (symbols) and the x86 driver sbpci.sys 5.12.01.5017; see docs/SYNTH.md.
 */

#include "ecw_voice.h"
#include "ecw_internal.h"

#include <math.h>
#include <string.h>

static int16_t wrap16(long v)
{
    v &= 0xFFFF;
    return (int16_t)(v < 0x8000 ? v : v - 0x10000);
}

/* FREQUENCY_TABLE: one octave in 1/128-semitone steps. The driver's table
 * equals round(2048 * 2^(i/1536)) exactly. */
static uint16_t freq_table[1536];
static int freq_table_ready;

static void init_freq_table(void)
{
    int i;
    for (i = 0; i < 1536; i++)
        freq_table[i] = (uint16_t)floor(2048.0 * pow(2.0, i / 1536.0) + 0.5);
    freq_table_ready = 1;
}

uint16_t ecw__freq_entry(int i)
{
    if (!freq_table_ready) init_freq_table();
    return freq_table[i];
}

/* pitch_to_freq (Alpha 0x23D70, x86 0x3592F). The driver passes the pitch
 * as a 16-bit value, so sums that overflow wrap around before the clamp. */
uint32_t ecw_pitch_to_freq(int pitch)
{
    int octaves = 0;
    if (!freq_table_ready) init_freq_table();
    pitch = wrap16(pitch);
    if (pitch < 0) {
        if (pitch < -ECW_PITCH_MAX) pitch = -ECW_PITCH_MAX;
        while (pitch < 0) {
            pitch += 0xC00;
            octaves++;
        }
        return (uint32_t)freq_table[pitch >> 1] >> octaves;
    }
    if (pitch > ECW_PITCH_MAX) pitch = ECW_PITCH_MAX;
    while (pitch >= 0xC00) {
        pitch -= 0xC00;
        octaves++;
    }
    return (uint32_t)freq_table[pitch >> 1] << octaves;
}

/* notto_start_voice (Alpha 0x1DC70, x86 0x33EDE): increment = freq << 5 */
uint32_t ecw_pitch_increment(int pitch)
{
    return ecw_pitch_to_freq(pitch) << 5;
}

/* EGS_setup (Alpha 0x1F5C0, x86 around 0x34860): pitch and sample for one layer */
static int setup_layer(const ecw_bank *b, unsigned inst, unsigned slot, const ecw_layer *l,
                       unsigned key, ecw_voice_setup *v)
{
    ecw_patch p;
    ecw_sample s;
    long base;

    memset(v, 0, sizeof(*v));
    v->instrument = inst;
    v->slot = slot;
    v->layer = *l;
    v->patch = l->patch;
    v->sample = ECW_NONE;
    if (ecw_get_patch(b, l->patch, &p) != ECW_OK) return 0;

    switch (p.key_scale) {
    case ECW_KEYS_FIXED:
        base = (long)l->coarse_tune * 256 + l->fine_tune + 0x3C00;
        break;
    case ECW_KEYS_HALF:
        base = ((long)key + 2L * l->coarse_tune) * 128 + l->fine_tune + 0x1E00;
        break;
    default:
        base = ((long)key + l->coarse_tune) * 256 + l->fine_tune;
        break;
    }
    v->base_pitch = wrap16(base);
    v->sample_note = wrap16((wrap16(v->base_pitch + 128) >> 8) - p.split_adjust);
    v->sample = ecw_find_sample(b, &p, v->sample_note);
    if (v->sample == ECW_NONE || ecw_get_sample(b, v->sample, &s) != ECW_OK) return 0;

    v->pitch = wrap16((long)v->base_pitch + s.tune + ECW_PITCH_OFFSET);
    v->increment = ecw_pitch_increment(v->pitch);
    return 1;
}

unsigned ecw_note_on(const ecw_bank *b, int drum, unsigned midi_bank, unsigned program,
                     unsigned key, unsigned velocity, ecw_voice_setup voices[2])
{
    ecw_instrument in;
    unsigned inst, map, n = 0;

    /* EGS_get_program (Alpha 0x1F150) */
    if (drum) {
        map = ecw_drum_map_for_kit(b, program);
        inst = map == ECW_NONE ? ECW_NONE : ecw_drum_instrument(b, map, key > 127 ? 127 : key);
    } else {
        map = ecw_patch_map_for_bank(b, midi_bank);
        inst = map == ECW_NONE ? ECW_NONE : ecw_program_instrument(b, map, program);
    }
    if (inst == ECW_NONE || ecw_get_instrument(b, inst, &in) != ECW_OK) return 0;
    if (in.type == ECW_INST_REGIONS) {
        inst = ecw_region_instrument(&in, key, velocity);
        if (inst == ECW_NONE || ecw_get_instrument(b, inst, &in) != ECW_OK) return 0;
    }
    if (in.type != ECW_INST_SAMPLE) return 0;

    /* EGS_key_down (Alpha 0x1F330) */
    switch (in.sub) {
    case ECW_SUB_MONO:
        n += setup_layer(b, inst, 0, &in.layer[0], key, &voices[n]);
        break;
    case ECW_SUB_STEREO:
        n += setup_layer(b, inst, 0, &in.layer[0], key, &voices[n]);
        n += setup_layer(b, inst, 1, &in.layer[1], key, &voices[n]);
        break;
    case ECW_SUB_KEY_SPLIT:
        n += setup_layer(b, inst, key <= in.split ? 0 : 1, &in.layer[key <= in.split ? 0 : 1], key, &voices[n]);
        break;
    case ECW_SUB_VEL_SPLIT:
        n += setup_layer(b, inst, velocity <= in.split ? 0 : 1, &in.layer[velocity <= in.split ? 0 : 1],
                         key, &voices[n]);
        break;
    default:
        break;
    }
    return n;
}
