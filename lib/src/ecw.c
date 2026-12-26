/*
 * ECW - reader for Ensoniq / Creative AudioPCI wavetable banks (.ECW)
 * See include/ecw.h, docs/FORMAT.md and docs/SYNTH.md.
 */

#ifdef _MSC_VER
#define _CRT_SECURE_NO_WARNINGS
#endif

#include "ecw.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* File layout */
#define HDR_SIZE        0x78C
#define OFS_COPYRIGHT   0x010
#define OFS_NAME        0x060
#define OFS_FILENAME    0x0B0
#define OFS_DESCRIPTION 0x1B0
#define OFS_INFO        0x200
#define OFS_DIR         0x704   /* 6 x (offset, size, count) */
#define OFS_ARRAYS      0x750   /* 4 x (offset, size, count) */
#define OFS_SAMPLES     0x784   /* (offset, size) */

#define MAP_SIZE        256     /* 128 x u16 */
#define INST_SIZE       23
#define PATCH_SIZE      76
#define SAMPLE_SIZE     16
#define SAMPLE_TAG      0x10u
#define PAD_BYTE        0xEE

enum { T_BANK, T_KIT, T_PMAP, T_DMAP, T_INST, T_PATCH, T_A1, T_A2, T_A3, T_SAMPLE, T_COUNT };

typedef struct {
    uint32_t offset, size, count;
} table;

struct ecw_bank {
    unsigned char *data;    /* whole file */
    size_t         size;
    table          t[T_COUNT];
    int16_t       *frames;  /* sample section, host order */
    ecw_info       info;
};

static uint16_t rd16(const unsigned char *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t rd32(const unsigned char *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static int s8(unsigned char b) { return b < 128 ? (int)b : (int)b - 256; }

static void set_err(char *err, size_t n, const char *fmt, ...)
{
    va_list ap;
    if (err == NULL || n == 0) return;
    va_start(ap, fmt);
    vsnprintf(err, n, fmt, ap);
    va_end(ap);
}

static void copy_text(char *dst, const unsigned char *src, size_t max)
{
    size_t i;
    for (i = 0; i < max && src[i] != 0; i++)
        dst[i] = (src[i] >= 0x20 && src[i] < 0x7F) || src[i] == '\r' || src[i] == '\n'
               ? (char)src[i] : (src[i] == 0xA9 ? 'c' : '?');
    dst[i] = '\0';
}

static ecw_result parse(ecw_bank *b, char *err, size_t en)
{
    static const char *names[T_COUNT] = {
        "bank map", "drum kit map", "patch maps", "drum maps", "instruments",
        "patches", "array #1", "array #2", "array #3", "sample headers"
    };
    static const uint32_t rec[T_COUNT] = {
        MAP_SIZE, MAP_SIZE, MAP_SIZE, MAP_SIZE, INST_SIZE, PATCH_SIZE, 2, 2, 2, SAMPLE_SIZE
    };
    const unsigned char *d = b->data;
    ecw_info *in = &b->info;
    uint32_t first, end_prev, k;
    size_t i;

    if (b->size < HDR_SIZE || memcmp(d, "ECLW", 4) != 0) {
        set_err(err, en, "not an ECW wavetable bank (no ECLW signature)");
        return ECW_ERR_FORMAT;
    }

    for (i = 0; i < T_COUNT; i++) {
        const unsigned char *p = d + (i < T_A1 ? OFS_DIR + 12 * i : OFS_ARRAYS + 12 * (i - T_A1));
        b->t[i].offset = rd32(p);
        b->t[i].size   = rd32(p + 4);
        b->t[i].count  = rd32(p + 8);
    }

    in->file_size     = (uint32_t)b->size;
    in->sample_offset = rd32(d + OFS_SAMPLES);
    in->sample_size   = rd32(d + OFS_SAMPLES + 4);

    if (in->sample_offset < HDR_SIZE || in->sample_offset > b->size ||
        in->sample_size != b->size - in->sample_offset || in->sample_size < 8 ||
        rd32(d + in->sample_offset) != SAMPLE_TAG || rd32(d + in->sample_offset + 4) != in->sample_size) {
        set_err(err, en, "sample section is missing or inconsistent with the file size");
        return ECW_ERR_FORMAT;
    }

    first = b->t[T_BANK].offset;
    end_prev = 0;
    for (i = 0; i < T_COUNT; i++) {
        const table *t = &b->t[i];
        if (t->count == 0 || t->size != t->count * rec[i] || t->offset < HDR_SIZE ||
            t->offset > in->sample_offset || t->size > in->sample_offset - t->offset ||
            ((i == T_BANK || i == T_KIT) && t->count != 1)) {
            set_err(err, en, "%s table is invalid (offset 0x%lX, size 0x%lX, count %lu)", names[i],
                    (unsigned long)t->offset, (unsigned long)t->size, (unsigned long)t->count);
            return ECW_ERR_FORMAT;
        }
        if (t->offset + t->size > end_prev) end_prev = t->offset + t->size;
        if (t->offset < first) first = t->offset;
    }
    if (first != HDR_SIZE) {
        set_err(err, en, "tables do not start right after the header");
        return ECW_ERR_FORMAT;
    }

    /* Filler between the last table and the sample section (v3 layout). */
    if (end_prev > in->sample_offset || in->sample_offset - end_prev > 3) {
        set_err(err, en, "unexpected gap before the sample section");
        return ECW_ERR_FORMAT;
    }
    in->sample_pad = in->sample_offset - end_prev;
    for (k = 0; k < in->sample_pad; k++)
        if (d[end_prev + k] != PAD_BYTE) {
            set_err(err, en, "bytes before the sample section are not 0xEE filler");
            return ECW_ERR_FORMAT;
        }

    /* Convert the sample section to aligned host-order frames. */
    in->frames = in->sample_size / 2;
    b->frames = (int16_t *)malloc((in->frames ? in->frames : 1) * sizeof(int16_t));
    if (b->frames == NULL) {
        set_err(err, en, "out of memory");
        return ECW_ERR_MEMORY;
    }
    for (i = 0; i < in->frames; i++) {
        uint16_t v = rd16(d + in->sample_offset + 2 * i);
        b->frames[i] = (int16_t)(v < 0x8000u ? (int)v : (int)v - 0x10000);
    }

    /* Sample headers must point inside the sample section. */
    for (k = 0; k < b->t[T_SAMPLE].count; k++) {
        const unsigned char *p = d + b->t[T_SAMPLE].offset + SAMPLE_SIZE * k;
        uint32_t s = rd32(p + 4) / 16, ls = rd32(p + 8) / 16, e = rd32(p + 12) / 16;
        if (s > e || ls > e || e > in->frames) {
            set_err(err, en, "sample header %lu points outside the sample section", (unsigned long)k);
            return ECW_ERR_FORMAT;
        }
    }

    copy_text(in->copyright, d + OFS_COPYRIGHT, 80);
    copy_text(in->name, d + OFS_NAME, 80);
    copy_text(in->filename, d + OFS_FILENAME, 256);
    copy_text(in->description, d + OFS_DESCRIPTION, 80);
    copy_text(in->info, d + OFS_INFO, 1280);

    in->bank_maps     = b->t[T_BANK].count;
    in->drum_kit_maps = b->t[T_KIT].count;
    in->patch_maps    = b->t[T_PMAP].count;
    in->drum_maps     = b->t[T_DMAP].count;
    in->instruments   = b->t[T_INST].count;
    in->patches       = b->t[T_PATCH].count;
    in->categories    = b->t[T_A1].count;
    in->alternatives  = b->t[T_A2].count < b->t[T_A3].count ? b->t[T_A2].count : b->t[T_A3].count;
    in->samples       = b->t[T_SAMPLE].count;
    return ECW_OK;
}

ecw_result ecw_open_memory(const void *data, size_t size, ecw_bank **bank, char *err, size_t err_size)
{
    ecw_bank *b;
    ecw_result r;

    *bank = NULL;
    b = (ecw_bank *)calloc(1, sizeof(*b));
    if (b == NULL || (b->data = (unsigned char *)malloc(size ? size : 1)) == NULL) {
        free(b);
        set_err(err, err_size, "out of memory");
        return ECW_ERR_MEMORY;
    }
    memcpy(b->data, data, size);
    b->size = size;
    r = parse(b, err, err_size);
    if (r != ECW_OK) {
        ecw_close(b);
        return r;
    }
    *bank = b;
    return ECW_OK;
}

ecw_result ecw_open_file(const char *path, ecw_bank **bank, char *err, size_t err_size)
{
    FILE *f;
    long n;
    unsigned char *buf;
    ecw_result r;

    *bank = NULL;
    f = fopen(path, "rb");
    if (f == NULL) {
        set_err(err, err_size, "cannot open %s", path);
        return ECW_ERR_IO;
    }
    if (fseek(f, 0, SEEK_END) != 0 || (n = ftell(f)) < 0 || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        set_err(err, err_size, "cannot determine the size of %s", path);
        return ECW_ERR_IO;
    }
    buf = (unsigned char *)malloc(n ? (size_t)n : 1);
    if (buf == NULL) {
        fclose(f);
        set_err(err, err_size, "out of memory");
        return ECW_ERR_MEMORY;
    }
    if (fread(buf, 1, (size_t)n, f) != (size_t)n) {
        free(buf);
        fclose(f);
        set_err(err, err_size, "cannot read %s", path);
        return ECW_ERR_IO;
    }
    fclose(f);
    r = ecw_open_memory(buf, (size_t)n, bank, err, err_size);
    free(buf);
    return r;
}

void ecw_close(ecw_bank *bank)
{
    if (bank == NULL) return;
    free(bank->frames);
    free(bank->data);
    free(bank);
}

const ecw_info *ecw_get_info(const ecw_bank *bank) { return &bank->info; }
const int16_t *ecw_frames(const ecw_bank *bank) { return bank->frames; }

static unsigned map_entry(const ecw_bank *b, int t, unsigned map, unsigned index)
{
    if (map >= b->t[t].count || index >= 128) return ECW_NONE;
    return rd16(b->data + b->t[t].offset + MAP_SIZE * map + 2 * index);
}

unsigned ecw_patch_map_for_bank(const ecw_bank *b, unsigned midi_bank)
{
    unsigned m = map_entry(b, T_BANK, 0, midi_bank);
    return m < b->t[T_PMAP].count ? m : ECW_NONE;
}

unsigned ecw_drum_map_for_kit(const ecw_bank *b, unsigned kit)
{
    unsigned m = map_entry(b, T_KIT, 0, kit);
    return m < b->t[T_DMAP].count ? m : ECW_NONE;
}

unsigned ecw_program_instrument(const ecw_bank *b, unsigned patch_map, unsigned program)
{
    unsigned i = map_entry(b, T_PMAP, patch_map, program);
    return i < b->t[T_INST].count ? i : ECW_NONE;
}

unsigned ecw_drum_instrument(const ecw_bank *b, unsigned drum_map, unsigned note)
{
    unsigned i = map_entry(b, T_DMAP, drum_map, note);
    return i < b->t[T_INST].count ? i : ECW_NONE;
}

static void parse_layer(const unsigned char *p, ecw_layer *l, int used)
{
    l->used        = used;
    l->patch       = rd16(p);
    l->amplitude   = s8(p[2]);
    l->pan         = s8(p[3]);
    l->coarse_tune = s8(p[4]);
    l->fine_tune   = s8(p[5]);
    l->delay       = (unsigned)((p[6] << 8) | p[7]);    /* big-endian in the driver */
    l->group       = p[9];
}

ecw_result ecw_get_instrument(const ecw_bank *b, unsigned index, ecw_instrument *out)
{
    const unsigned char *p;
    unsigned i;

    if (index >= b->t[T_INST].count) return ECW_ERR_RANGE;
    p = b->data + b->t[T_INST].offset + INST_SIZE * index;
    memset(out, 0, sizeof(*out));
    memcpy(out->raw, p, INST_SIZE);
    out->type = p[0];

    if (p[0] == ECW_INST_SAMPLE) {
        /* Driver: EGS_key_down. Unknown sub-types play nothing. */
        out->sub = p[1];
        out->split = p[2];
        parse_layer(p + 3, &out->layer[0], p[1] <= ECW_SUB_VEL_SPLIT);
        parse_layer(p + 13, &out->layer[1], p[1] >= ECW_SUB_STEREO && p[1] <= ECW_SUB_VEL_SPLIT);
    } else if (p[0] == ECW_INST_REGIONS) {
        /* Driver: EGS_get_program. Byte 1 non-zero selects by velocity. */
        out->by_velocity = p[1] != 0;
        out->region_count = 7;
        for (i = 0; i < 7; i++) {
            out->region[i].instrument = rd16(p + 2 + 3 * i);
            out->region[i].max        = p[4 + 3 * i];
        }
    }
    return ECW_OK;
}

unsigned ecw_region_instrument(const ecw_instrument *inst, unsigned key, unsigned velocity)
{
    unsigned i, v = inst->by_velocity ? velocity : key;
    if (inst->type != ECW_INST_REGIONS) return ECW_NONE;
    for (i = 0; i < inst->region_count; i++)
        if (v <= inst->region[i].max) return inst->region[i].instrument;
    return ECW_NONE;
}

static void parse_env(const unsigned char *p, ecw_envelope *e)
{
    unsigned i;
    e->velocity_to_release = s8(p[0]);
    for (i = 0; i < 4; i++) {
        e->time[i]  = p[1 + 2 * i];
        e->level[i] = p[2 + 2 * i];
    }
    e->time_release       = p[9];
    e->velocity_to_level  = p[10];
    e->velocity_to_attack = p[11];
    e->key_to_time        = s8(p[12]);
    e->mode               = p[13];
}

ecw_result ecw_get_patch(const ecw_bank *b, unsigned index, ecw_patch *out)
{
    const unsigned char *p;

    if (index >= b->t[T_PATCH].count) return ECW_ERR_RANGE;
    p = b->data + b->t[T_PATCH].offset + PATCH_SIZE * index;
    memset(out, 0, sizeof(*out));
    memcpy(out->raw, p, PATCH_SIZE);
    out->pitch_env_depth = s8(p[0x00]);
    out->lfo_pitch_depth = s8(p[0x01]);
    out->key_scale       = p[0x02];
    out->amp_key_slope   = s8(p[0x03]);
    out->amp_key_center  = p[0x04];
    out->amp_key_mode    = p[0x05];
    out->sample_ref      = rd16(p + 0x0B);
    out->checksum        = rd16(p + 0x0D);
    out->split_adjust    = s8(p[0x10]);
    parse_env(p + 0x1B, &out->env[ECW_ENV_PITCH]);
    parse_env(p + 0x2A, &out->env[ECW_ENV_WAVE]);
    parse_env(p + 0x39, &out->env[ECW_ENV_AMP]);
    out->lfo.depth       = p[0x48];
    out->lfo.rate        = p[0x49];
    out->lfo.fade_in     = p[0x4A];
    out->lfo.phase       = p[0x4B];
    return ECW_OK;
}

ecw_result ecw_get_sample(const ecw_bank *b, unsigned index, ecw_sample *out)
{
    const unsigned char *p;

    if (index >= b->t[T_SAMPLE].count) return ECW_ERR_RANGE;
    p = b->data + b->t[T_SAMPLE].offset + SAMPLE_SIZE * index;
    memset(out, 0, sizeof(*out));
    memcpy(out->raw, p, SAMPLE_SIZE);
    out->max_note    = p[0];
    out->flags       = p[1];
    out->looped      = ((p[1] & 7) >= 2 && (p[1] & 7) <= 6) || (p[1] & 0x80);
    out->transwave   = (p[1] & 0x80) != 0;
    out->tune        = (int)rd16(p + 2) < 0x8000 ? (int)rd16(p + 2) : (int)rd16(p + 2) - 0x10000;
    out->start       = rd32(p + 4) / 16;
    out->loop_start  = rd32(p + 8) / 16;
    out->end         = rd32(p + 12) / 16;
    out->start16     = rd32(p + 4);
    out->loop_start16 = rd32(p + 8);
    out->end16       = rd32(p + 12);
    return ECW_OK;
}

unsigned ecw_category(const ecw_bank *b, unsigned index)
{
    return index < b->t[T_A1].count ? rd16(b->data + b->t[T_A1].offset + 2 * index) : ECW_NONE;
}

unsigned ecw_alt_checksum(const ecw_bank *b, unsigned index)
{
    return index < b->t[T_A2].count ? rd16(b->data + b->t[T_A2].offset + 2 * index) : ECW_NONE;
}

unsigned ecw_alt_sample(const ecw_bank *b, unsigned index)
{
    return index < b->t[T_A3].count ? rd16(b->data + b->t[T_A3].offset + 2 * index) : ECW_NONE;
}

/* Driver: get_wave_ptr (Alpha 0x21C10). */
unsigned ecw_find_sample(const ecw_bank *b, const ecw_patch *patch, int note)
{
    unsigned ref = patch->sample_ref, want = patch->checksum ? patch->checksum : 1;
    unsigned first, alt, i;

    if (note < 0 || note > 127) note = 60;
    if (ref > 400) ref = 0;
    first = ecw_category(b, ref);
    if (first == ECW_NONE) {
        alt = 0;                        /* empty category: the driver uses alternative 0 */
    } else if (ecw_alt_checksum(b, first) == want) {
        alt = first;
    } else {
        /* Alternatives run until a zero checksum; fall back to the first. */
        alt = first;
        for (i = first; ; i++) {
            unsigned c = ecw_alt_checksum(b, i);
            if (c == 0 || c == ECW_NONE) break;
            if (ecw_alt_checksum(b, i + 1) == want) {
                alt = i + 1;
                break;
            }
        }
    }

    i = ecw_alt_sample(b, alt);
    if (i == ECW_NONE) return ECW_NONE;
    /* First header whose highest note reaches the note (bounded by the table). */
    for (; i < b->t[T_SAMPLE].count; i++)
        if (b->data[b->t[T_SAMPLE].offset + SAMPLE_SIZE * i] >= (unsigned)note) return i;
    return ECW_NONE;
}

const char *ecw_result_string(ecw_result r)
{
    switch (r) {
    case ECW_OK:         return "success";
    case ECW_ERR_IO:     return "I/O error";
    case ECW_ERR_MEMORY: return "out of memory";
    case ECW_ERR_FORMAT: return "invalid ECW bank";
    case ECW_ERR_RANGE:  return "index out of range";
    }
    return "unknown error";
}
