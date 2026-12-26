/*
 * ECW - reader for Ensoniq / Creative AudioPCI wavetable banks (.ECW)
 *
 * Portable C99, no dependencies. Byte order and alignment are handled
 * explicitly, so it works on any host and with both the v2 (unaligned)
 * and v3 (4-byte aligned) bank layouts.
 *
 * Field meanings are confirmed against the AudioPCI drivers' own code
 * (NT 4.0 Alpha eapci40.sys, x86 WDM sbpci.sys 5.12.01.5017) unless marked
 * "unverified". Raw record bytes are always available. See docs/FORMAT.md
 * and docs/SYNTH.md.
 */

#ifndef ECW_H
#define ECW_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ECW_NONE 0xFFFFu    /* "no entry" in maps, arrays and lookups */

typedef enum {
    ECW_OK = 0,
    ECW_ERR_IO,             /* file cannot be opened or read */
    ECW_ERR_MEMORY,         /* out of memory */
    ECW_ERR_FORMAT,         /* not an ECW bank, or a structure is inconsistent */
    ECW_ERR_RANGE           /* index out of range */
} ecw_result;

typedef struct ecw_bank ecw_bank;

/* Header text and table directory. */
typedef struct {
    char copyright[81];
    char name[81];          /* waveset name, shown by the driver's control panel */
    char filename[257];     /* internal file name (not used by drivers) */
    char description[81];
    char info[1281];

    uint32_t file_size;
    uint32_t sample_offset;  /* file offset of the sample section */
    uint32_t sample_size;    /* size of the sample section in bytes */
    uint32_t sample_pad;     /* 0xEE filler bytes before it: 0 = v2 layout, 1-3 = v3 */

    unsigned bank_maps;      /* always 1 */
    unsigned drum_kit_maps;  /* always 1 */
    unsigned patch_maps;     /* melodic program maps (GM, GS variations) */
    unsigned drum_maps;      /* drum kits */
    unsigned instruments;
    unsigned patches;
    unsigned categories;     /* array #1: sample category -> first alternative */
    unsigned alternatives;   /* arrays #2 and #3: checksum and sample header per alternative */
    unsigned samples;        /* sample headers */
    size_t   frames;         /* 16-bit sample frames in the sample section */
} ecw_info;

/* One sound layer of a sample instrument (10-byte sub-header). */
typedef struct {
    int      used;
    unsigned patch;          /* patch index */
    int      amplitude;      /* signed, in dB */
    int      pan;            /* signed (unverified scale) */
    int      coarse_tune;    /* semitones, signed */
    int      fine_tune;      /* 1/256 semitone, signed */
    unsigned delay;          /* start delay: big-endian u16, counted down by 11 per 256-frame block */
    unsigned group;          /* drum exclusive group, low 3 bits used (0 = none) */
} ecw_layer;

typedef enum {
    ECW_INST_SAMPLE  = 2,    /* one or two layers */
    ECW_INST_REGIONS = 255   /* ranges of key or velocity that select other instruments */
} ecw_instrument_type;

typedef enum {
    ECW_SUB_MONO      = 0,   /* layer 0 */
    ECW_SUB_STEREO    = 1,   /* layers 0 and 1 together */
    ECW_SUB_KEY_SPLIT = 2,   /* layer 0 if key <= split, else layer 1 */
    ECW_SUB_VEL_SPLIT = 3    /* layer 0 if velocity <= split, else layer 1 */
} ecw_instrument_sub;

typedef struct {
    unsigned instrument;
    unsigned max;            /* highest key (or velocity) of this region */
} ecw_region;

typedef struct {
    int           type;      /* ecw_instrument_type, or another raw value */
    int           sub;       /* ecw_instrument_sub (sample type only) */
    unsigned      split;     /* split key or velocity (sub-types 2 and 3) */
    ecw_layer     layer[2];  /* layer[0] = bytes 3-12, layer[1] = bytes 13-22 */
    int           by_velocity;   /* regions: compare velocity instead of key */
    unsigned      region_count;
    ecw_region    region[7];
    unsigned char raw[23];
} ecw_instrument;

/* Envelope (14-byte block), as the driver uses it (docs/SYNTH.md). Times are
 * indexes into the driver's envelope time table (0-100); levels are 0-127.
 * The envelope starts at level 0 and moves through four segments, then
 * holds the last level until note-off (mode 0). */
typedef struct {
    int      velocity_to_release;   /* byte 0, signed: higher velocity shortens release */
    unsigned time[4];               /* bytes 1, 3, 5, 7: segment times */
    unsigned level[4];              /* bytes 2, 4, 6, 8: segment target levels; level[3] = sustain */
    unsigned time_release;          /* byte 9 */
    unsigned velocity_to_level;     /* byte 10: 0 = no velocity effect, 127 = full */
    unsigned velocity_to_attack;    /* byte 11: higher velocity shortens the first segment */
    int      key_to_time;           /* byte 12, signed: keys above 66 shorten segments 2-4 */
    unsigned mode;                  /* byte 13: 0 sustain, 1 release automatically, 2 loop */
} ecw_envelope;

/* LFO (4 bytes at patch 0x48) */
typedef struct {
    unsigned depth;    /* byte 0 */
    unsigned rate;     /* byte 1: LFO rate table index */
    unsigned fade_in;  /* byte 2: envelope time index over which depth rises to full */
    unsigned phase;    /* byte 3: start phase, in 1/128 cycle */
} ecw_lfo;

enum { ECW_ENV_PITCH = 0, ECW_ENV_WAVE = 1, ECW_ENV_AMP = 2 };

typedef enum {
    ECW_KEYS_NORMAL = 0,     /* 12 keys per octave */
    ECW_KEYS_FIXED  = 1,     /* every key plays note 60 */
    ECW_KEYS_HALF   = 2      /* 24 keys per octave, centered on note 60 */
} ecw_key_scale;

/* Patch (76 bytes). */
typedef struct {
    int           pitch_env_depth;   /* 0x00: signed, pitch envelope -> pitch */
    int           lfo_pitch_depth;   /* 0x01: signed, LFO -> pitch */
    unsigned      key_scale;         /* 0x02: ecw_key_scale */
    int           amp_key_slope;     /* 0x03: amplitude key scaling, signed, 1/12 dB per key */
    unsigned      amp_key_center;    /* 0x04: key where amplitude key scaling starts */
    unsigned      amp_key_mode;      /* 0x05: 1 = keys below the center, 2 = keys above, else off */
    unsigned      sample_ref;        /* 0x0B: sample category (array #1 index) */
    unsigned      checksum;          /* 0x0D: preferred sample alternative (0 = 1) */
    int           split_adjust;      /* 0x10: signed, subtracted from the note that picks a sample */
    ecw_envelope  env[3];            /* 0x1B pitch, 0x2A wave (transwave), 0x39 amplitude */
    ecw_lfo       lfo;               /* 0x48 */
    unsigned char raw[76];
} ecw_patch;

/* Sample header (16 bytes). Positions are in 16-bit frames from the start
 * of the sample section, converted from the file's bit offsets. */
typedef struct {
    unsigned max_note;       /* highest note for this header */
    unsigned flags;          /* raw flags byte */
    int      looped;         /* flags & 7 in 2..6, or transwave (x86 driver loop mode table) */
    int      transwave;      /* flags & 0x80: the wave envelope applies */
    int      tune;           /* pitch offset in 1/256 semitone: (int16)(byte3 << 8 | byte2) */
    uint32_t start;
    uint32_t loop_start;
    uint32_t end;            /* end of data, also the loop end */
    uint32_t start16;        /* the same three positions exactly as stored: in 1/16 frames */
    uint32_t loop_start16;   /* (bit offsets). Some are not whole frames; the driver uses */
    uint32_t end16;          /* these values directly. */
    unsigned char raw[16];
} ecw_sample;

/* Opening and closing. err (may be NULL) receives a message on failure. */
ecw_result ecw_open_file(const char *path, ecw_bank **bank, char *err, size_t err_size);
ecw_result ecw_open_memory(const void *data, size_t size, ecw_bank **bank, char *err, size_t err_size);
void       ecw_close(ecw_bank *bank);

const ecw_info *ecw_get_info(const ecw_bank *bank);

/* MIDI mapping. Each returns an index, or ECW_NONE if nothing is mapped. */
unsigned ecw_patch_map_for_bank(const ecw_bank *bank, unsigned midi_bank);
unsigned ecw_drum_map_for_kit(const ecw_bank *bank, unsigned kit);
unsigned ecw_program_instrument(const ecw_bank *bank, unsigned patch_map, unsigned program);
unsigned ecw_drum_instrument(const ecw_bank *bank, unsigned drum_map, unsigned note);

/* Records. */
ecw_result ecw_get_instrument(const ecw_bank *bank, unsigned index, ecw_instrument *out);
ecw_result ecw_get_patch(const ecw_bank *bank, unsigned index, ecw_patch *out);
ecw_result ecw_get_sample(const ecw_bank *bank, unsigned index, ecw_sample *out);

/* Region instruments: the instrument selected by key and velocity, as the
 * driver does it (one level, no recursion). ECW_NONE if no region matches. */
unsigned ecw_region_instrument(const ecw_instrument *inst, unsigned key, unsigned velocity);

/* The sample header for a patch and note, as the driver's get_wave_ptr:
 * category -> alternative with the patch's checksum (else the first) ->
 * first header whose max_note >= note. note outside 0..127 means 60.
 * ECW_NONE if the patch's category is empty. */
unsigned ecw_find_sample(const ecw_bank *bank, const ecw_patch *patch, int note);

/* Raw lookup arrays (ECW_NONE if out of range). */
unsigned ecw_category(const ecw_bank *bank, unsigned index);
unsigned ecw_alt_checksum(const ecw_bank *bank, unsigned index);
unsigned ecw_alt_sample(const ecw_bank *bank, unsigned index);

/* The whole sample section as host-order, aligned 16-bit frames. */
const int16_t *ecw_frames(const ecw_bank *bank);

const char *ecw_result_string(ecw_result r);

#ifdef __cplusplus
}
#endif

#endif /* ECW_H */
