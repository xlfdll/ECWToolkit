/*
 * ECW synth. Follows the x86 driver sbpci.sys 5.12.01.5017; addresses in
 * comments are its virtual addresses (image base 0x10000). docs/SYNTH.md
 * describes the algorithms.
 *
 * Gains are kept as IEEE 754 single-precision bit patterns, as in the
 * driver: adding to the bit pattern multiplies the gain (0x800000 = 6.02 dB),
 * and the patterns are clamped and ramped as integers.
 */

#include "ecw_synth.h"
#include "ecw_voice.h"
#include "ecw_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------------
 * Driver tables
 * ------------------------------------------------------------------------ */

/* ENV_TIME_TABLE (x86 0x3A268): envelope times in 256-frame blocks */
static const int16_t env_time_table[101] = {
    1, 1, 2, 3, 4, 5, 6, 6, 7, 8, 8, 9, 10, 10, 11, 12, 13, 14, 15, 16, 17, 19, 20, 21, 23, 25,
    26, 28, 30, 33, 35, 37, 40, 43, 46, 50, 53, 57, 61, 66, 70, 75, 81, 87, 93, 100, 107, 115,
    123, 132, 141, 151, 162, 174, 187, 200, 214, 230, 246, 264, 283, 303, 325, 349, 374, 401,
    429, 460, 493, 529, 567, 607, 651, 698, 748, 802, 859, 921, 987, 1058, 1134, 1215, 1303,
    1396, 1496, 1604, 1719, 1842, 1975, 2116, 2268, 2431, 2606, 2793, 2993, 3208, 3438, 3685,
    3950, 4233, 32000
};

/* LFO_RATE_TABLE (x86 0x3A338): phase increment per block, 65536 = one cycle */
static const uint16_t lfo_rate_table[100] = {
    25, 50, 76, 101, 126, 152, 177, 202, 228, 253, 278, 304, 329, 354, 380, 405, 430, 456, 481,
    506, 532, 557, 582, 608, 633, 658, 684, 709, 734, 760, 859, 957, 1056, 1155, 1254, 1353,
    1452, 1551, 1650, 1749, 1848, 1947, 2045, 2144, 2243, 2342, 2441, 2540, 2639, 2738, 2837,
    2936, 3035, 3134, 3232, 3331, 3430, 3529, 3628, 3727, 3826, 3925, 4024, 4123, 4222, 4320,
    4419, 4518, 4617, 4716, 4815, 4914, 5013, 5112, 5211, 5310, 5409, 5507, 5606, 5705, 5804,
    5903, 6002, 6101, 6200, 6299, 7060, 7821, 8581, 9342, 10103, 10864, 11625, 12386, 13147,
    13908, 14668, 15429, 16190, 16951
};

/* MIDI_VOLUME_TABLE (x86 0x3B008): CC 7 and CC 11 gain, float bit-pattern offsets */
static const int32_t midi_volume_table[128] = {
    -88752946, -65802240, -64757760, -63713280, -62668800, -61624320, -60579840, -59535360,
    -58490880, -57446400, -56401920, -55357440, -54312960, -53268480, -52224000, -51179520,
    -50135040, -49090560, -48046080, -47001600, -45957120, -44912640, -43868160, -42823680,
    -41779200, -40734720, -39690240, -38645760, -37601280, -36556800, -35512320, -34467840,
    -33423360, -32727040, -32030720, -31334400, -30638080, -29941760, -29245440, -28549120,
    -27852800, -27156480, -26460160, -25763840, -25067520, -24649729, -24231935, -23814144,
    -23396350, -22978560, -22560769, -22142975, -21725184, -21307392, -20889600, -20471807,
    -20054015, -19636224, -19218432, -18800640, -18382847, -17965055, -17547264, -17129472,
    -16711680, -16390301, -16068923, -15747544, -15426166, -15104788, -14783409, -14462030,
    -14140651, -13819273, -13497895, -13176516, -12855138, -12533760, -12212381, -11891003,
    -11569624, -11248246, -10926868, -10605489, -10284110, -9962731, -9641354, -9319974,
    -8998596, -8677218, -8355840, -8130006, -7904173, -7678340, -7452505, -7226672, -7000839,
    -6775005, -6549172, -6323339, -6097504, -5871671, -5645837, -5420004, -5194171, -4968337,
    -4742504, -4516669, -4290836, -4065003, -3839170, -3613335, -3387502, -3161668, -2935835,
    -2710002, -2484168, -2258335, -2032500, -1806667, -1580834, -1355001, -1129167, -903334,
    -677499, -451666, -225833, 0
};

#define GAIN_MIN     0x37800000   /* 2^-16 */
#define GAIN_MAX     0x3F7FF800   /* just below 1.0 */
#define GAIN_SILENT  0x3A800000   /* 2^-10: voices at or below this are skipped */
#define AMP_BASE     0x38D40000   /* voice gain before layer amplitude and envelope */
#define AMP_DB       0x154000     /* one dB of layer amplitude */
#define AMP_KEY      (-0x1C555)   /* amplitude key scaling, per key and slope unit */
#define PRIO_RELEASED (-6800)     /* voice priority after note-off (0xE570) */

/* The driver reads its time table with an unchecked index in two places
 * (LFO fade-in, LFO rate). These reproduce what lies beyond each table in
 * the driver's data: 3 zero words, the LFO rate table, the frequency table. */
static int env_time_ext(unsigned i)
{
    if (i <= 100) return env_time_table[i];
    if (i <= 103) return 0;
    if (i <= 203) return (int16_t)lfo_rate_table[i - 104];
    return (int16_t)ecw__freq_entry((int)i - 204);
}

static uint16_t lfo_rate_ext(unsigned i)
{
    return i < 100 ? lfo_rate_table[i] : ecw__freq_entry((int)i - 100);
}

/* LFO_WAVES (x86 0x3B270): a triangle, 256 steps per cycle */
static int lfo_wave(unsigned i)
{
    i &= 255;
    if (i < 64) return (int)(2 * i + 1);
    if (i < 128) return (int)(127 - 2 * (i - 64));
    if (i < 192) return -(int)(2 * (i - 128) + 1);
    return -(int)(127 - 2 * (i - 192));
}

static int16_t w16(long v)
{
    v &= 0xFFFF;
    return (int16_t)(v < 0x8000 ? v : v - 0x10000);
}

/* ------------------------------------------------------------------------
 * State
 * ------------------------------------------------------------------------ */

enum { ST_ATTACK = 0, ST_DECAY1, ST_DECAY2, ST_DECAY3, ST_SUSTAIN, ST_RELEASE, ST_FADE, ST_OFF };

typedef struct {
    int32_t  inc, level, target;
    int      stage;
    uint16_t scale;            /* velocity scaling of all levels */
    int16_t  key_time;         /* key scaling, added to segment times */
    /* transwave */
    uint32_t tw_step;
    unsigned tw_count, tw_index;
    uint32_t tw_loop_start, tw_end;
} env_state;

typedef struct {
    uint16_t phase, rate;
    int16_t  out, depth, ramp, max;
} lfo_state;

/* Playback state of one voice: the driver's "notto" block (x86 0x54190 + 64 * voice) */
typedef struct {
    int      active, looped;
    uint32_t base;             /* frame index the positions count from */
    uint32_t end16;            /* end, in 1/16 frames from base */
    uint32_t pos;              /* 16.16 frames from base; under one frame after each block */
    uint32_t inc;              /* 16.16 frames per output frame */
    uint32_t loop_base;        /* loop region used at the next wrap: start frame, */
    uint32_t loop_len16;       /* and length in 1/16 frames */
    int32_t  gain, ramp;       /* float bit patterns */
    int      ramp_pending;
    int      killing;          /* fast ramp-down to silence (flag bit 31) */
    int      fixed;            /* MIDI channel 10: one sample frame per output frame, constant
                                * gain, no interpolation and no loop (flag bit 3) */
    int      bus;              /* pan position 0-4 */
} mix_voice;

typedef struct {
    int        used;
    int        delayed;        /* counting down the layer delay */
    int        start_pending;  /* start at the next block */
    int        delay;
    unsigned   channel, key, velocity;
    int16_t    priority;
    uint16_t   age;
    ecw_patch  patch;
    ecw_layer  layer;
    ecw_sample sample;
    env_state  env[3];         /* pitch, wave, amplitude */
    lfo_state  lfo;
    int        transwave;
    int16_t    pitch, glide_target, glide_step, pitch_env_out;
    uint32_t   freq;
    int32_t    amp_offset;     /* layer amplitude and key scaling */
    int32_t    env_gain;       /* amplitude envelope part of the gain */
    int32_t    gain;           /* computed gain */
    int        bus;
    int        dirty;          /* gain or pan changed */
} voice;

typedef struct {
    unsigned char cc[128];
    unsigned program, bank;
    unsigned bend_range;
    int16_t  bend;
    int      data_to_bend;     /* CC 6 sets the bend range (RPN 0 selected) */
    uint32_t pan_mask;         /* voices (number mod 32) whose pan and volume need updating */
    uint32_t held[4];          /* keys down */
    uint32_t sostenuto[4];     /* keys held by the sostenuto pedal */
    uint32_t sustained[4];     /* keys released while the sustain pedal was down */
    unsigned char group_key[8];    /* last key of each drum exclusive group */
} channel;

struct ecw_synth {
    const ecw_bank *bank;
    const int16_t  *frames;
    size_t          frame_count;
    channel         ch[16];
    voice           v[ECW_SYNTH_VOICES];
    mix_voice       m[ECW_SYNTH_VOICES];
    float           bus[5][ECW_SYNTH_BLOCK];    /* pan buses, 0 = left */
    int32_t         mix[ECW_SYNTH_BLOCK * 2];   /* integer stereo output */
    int32_t         dry[ECW_SYNTH_BLOCK * 2];
    int             chorus, reverb;
    int             cur;      /* the channel of the last note or pedal event, -1 before any:
                               * the driver's "current channel" (x86 0xA283C), which the
                               * envelopes read the release-time controller from */
    ecw_fx          fx;
    int16_t         block[ECW_SYNTH_BLOCK * 2];
    unsigned        block_left;
};

/* ------------------------------------------------------------------------
 * Envelopes (x86 0x35501-0x35914)
 * ------------------------------------------------------------------------ */

static void env_init(env_state *e)    /* env_state_init */
{
    memset(e, 0, sizeof(*e));
    e->stage = ST_OFF;
    e->scale = 0xFDE8;
}

static void env_start(env_state *e, const ecw_envelope *p, const channel *c, unsigned vel, unsigned key)
{   /* env_start_attack */
    int16_t t;
    e->level = 0;
    e->target = (int32_t)e->scale * (int32_t)p->level[0];
    t = w16(((-(long)p->velocity_to_attack * (long)vel) >> 7) + c->cc[73] + (long)p->time[0] - 64);
    if (t <= 0) {
        e->level = e->target;
        e->inc = 1;
    } else {
        if (t > 100) t = 100;
        e->inc = e->target / env_time_table[t] + 1;
    }
    e->stage = ST_ATTACK;
    e->key_time = w16(((66L - (long)key) * p->key_to_time) >> 6);
}

static void env_segment(env_state *e, int t)    /* compute_env_increment */
{
    int16_t time = w16(t);
    if (time <= 0) {
        e->inc = e->target - e->level;
        if (e->inc == 0 && e->stage != ST_SUSTAIN) e->inc = 1;
    } else {
        int32_t tt;
        if (time > 100) time = 100;
        tt = env_time_table[time];
        e->inc = (e->target - e->level) / tt;
        if (e->inc == 0) {      /* level already there: hold for the segment time */
            e->inc = 1;
            e->target = tt + e->level;
        }
    }
}

static void env_release(env_state *e, const ecw_envelope *p, const channel *c, unsigned vel)
{   /* env_go_into_release */
    int16_t t = w16(((-(long)p->velocity_to_release * (long)vel) >> 7) + c->cc[72] + (long)p->time_release - 64);
    int32_t tt;
    if (t <= 0) t = 1;
    else if (t > 100) t = 100;
    tt = env_time_table[t];
    e->inc = -(e->level / tt);
    e->target = 0;
    if (e->inc == 0) {
        e->inc = 1;
        e->target = tt + e->level;
    }
    e->stage = ST_RELEASE;
}

static void env_key_up(env_state *e, const ecw_envelope *p, const channel *c, unsigned vel)
{
    if (p->mode != 1) env_release(e, p, c, vel);
}

static void env_silence(env_state *e)    /* env_to_silence */
{
    e->level = 0;
    e->target = 0;
    e->inc = -1;
    e->stage = ST_RELEASE;
}

/* c is the current channel, not necessarily the voice's: see ecw_synth.cur */
static void env_next(env_state *e, const ecw_envelope *p, const channel *c)
{   /* env_next_stage */
    switch (e->stage) {
    case ST_ATTACK:
    case ST_DECAY1:
    case ST_DECAY2: {
        int k = e->stage + 1;
        e->target = (int32_t)e->scale * (int32_t)p->level[k];
        env_segment(e, (int)p->time[k] + e->key_time);
        e->stage = k;
        break;
    }
    case ST_DECAY3:
        if (p->mode == 1) {
            env_release(e, p, c, 0);
        } else if (p->mode == 2) {
            e->target = (int32_t)e->scale * (int32_t)p->level[0];
            env_segment(e, (int)p->time[0] + e->key_time);
            e->stage = ST_ATTACK;
        } else {
            e->target = e->level;
            e->inc = 0;
            e->stage = ST_SUSTAIN;
        }
        break;
    case ST_RELEASE:
        e->inc = -1;
        e->target = 0;
        e->stage = ST_FADE;
        break;
    case ST_FADE:
        e->stage = ST_OFF;
        break;
    default:
        break;
    }
}

static int env_tick(env_state *e)    /* returns 1 when the segment target is reached */
{
    e->level += e->inc;
    if ((e->level > e->target) != (e->inc < 0)) {
        e->level = e->target;
        return 1;
    }
    return 0;
}

/* ------------------------------------------------------------------------
 * LFO (x86 0x3574E, 0x357A7)
 * ------------------------------------------------------------------------ */

static void lfo_start(lfo_state *l, const ecw_lfo *p)
{
    int t = env_time_ext(p->fade_in);
    if (t == 0) t = 1;
    l->phase = (uint16_t)(p->phase << 9);
    l->rate = lfo_rate_ext(p->rate);
    l->depth = 0;
    l->max = (int16_t)(p->depth << 7);
    l->ramp = w16(l->max / t);
    /* the output is not reset: it keeps the previous note's value until the
     * next phase step */
}

static void lfo_tick(lfo_state *l, unsigned mod_wheel)
{
    uint16_t old = l->phase;
    l->depth = w16(l->depth + l->ramp);
    if (l->depth > l->max) l->depth = l->max;
    l->phase = (uint16_t)(l->phase + l->rate);
    if ((l->phase >> 8) != (old >> 8))
        l->out = w16((long)lfo_wave(l->phase >> 8) * ((l->depth >> 7) + (long)mod_wheel));
}

/* ------------------------------------------------------------------------
 * Voices
 * ------------------------------------------------------------------------ */

static int is_drum(const channel *c, unsigned ch)
{
    return ch == 9 || c->bank == 100;
}

/* compute_freq_filter_vol (x86 0x34092), sample voices */
static void voice_compute(ecw_synth *s, voice *v)
{
    channel *c = &s->ch[v->channel];
    long pitch;
    int32_t g;

    if (v->glide_step != 0) {
        int16_t p = w16(v->pitch + v->glide_step);
        if ((v->glide_step > 0) ? p >= v->glide_target : p < v->glide_target) p = v->glide_target;
        v->pitch = p;
    }
    pitch = (long)v->pitch + c->bend;
    if (v->patch.lfo_pitch_depth) pitch += ((long)v->lfo.out * v->patch.lfo_pitch_depth) >> 10;
    if (v->patch.pitch_env_depth) {
        if (v->env[0].stage != ST_SUSTAIN)
            v->pitch_env_out = w16(((long)(v->env[0].level >> 8) * v->patch.pitch_env_depth) >> 8);
        pitch += v->pitch_env_out;
    }
    v->freq = ecw_pitch_to_freq((int)pitch);

    g = midi_volume_table[c->cc[11] & 127] + midi_volume_table[c->cc[7] & 127] + v->amp_offset;
    if (c->pan_mask & (1u << ((unsigned)(v - s->v) & 31))) {
        unsigned cp = c->cc[10];
        int lp = v->layer.pan, pan;
        if (cp <= 64) pan = ((lp + 64) * (int)cp) >> 6;
        else pan = 127 - (((63 - lp) * (127 - (int)cp)) >> 6);
        v->bus = ((pan & 0xFFFF) + 16) >> 5;
        if (v->bus > 4) v->bus = 4;    /* the driver does not clamp; banks stay in range */
        v->dirty |= 1;
        c->pan_mask &= ~(1u << ((unsigned)(v - s->v) & 31));
    }
    if (v->env[2].stage != ST_SUSTAIN) {
        v->env_gain = v->env[2].level * 12;
        v->dirty |= 1;
    }
    g += v->env_gain;
    if (g < GAIN_MIN || g > GAIN_MAX) g = g < GAIN_MIN ? GAIN_MIN : GAIN_MAX;
    v->gain = g;
}

/* notto update (x86 0x33E68): pass frequency and gain to playback */
static void voice_to_mixer(ecw_synth *s, unsigned i)
{
    voice *v = &s->v[i];
    mix_voice *m = &s->m[i];
    if (!m->fixed) m->inc = v->freq << 5;
    if (m->killing) {    /* keep ramping down to silence */
        m->bus = v->bus;
        m->ramp = (GAIN_MIN - m->gain) >> 8;
        m->ramp_pending = 1;
    } else if (v->dirty & 1) {
        m->bus = v->bus;
        m->ramp = (v->gain - m->gain) >> 8;
        m->ramp_pending = 1;
    } else {
        m->ramp = 0;
        m->ramp_pending = 0;
    }
    v->dirty = 0;
}

/* notto_start_voice (x86 0x33EDE) */
static void mixer_start(ecw_synth *s, unsigned i)
{
    voice *v = &s->v[i];
    mix_voice *m = &s->m[i];
    m->ramp = 0;
    m->ramp_pending = 0;
    m->gain = v->gain;
    m->inc = v->freq << 5;
    /* positions from the header's 1/16-frame values, counted from the
     * start frame (x86 0x33F08) */
    m->base = v->sample.start16 >> 4;
    m->end16 = v->sample.end16 - (m->base << 4);
    m->pos = (v->sample.start16 - (m->base << 4)) << 12;
    m->bus = v->bus;
    m->looped = v->sample.looped;
    m->loop_base = m->base + ((v->sample.loop_start16 - (m->base << 4)) >> 4);
    m->loop_len16 = v->sample.end16 - v->sample.loop_start16;
    m->active = 1;
    m->killing = 0;
    /* channel 10 plays one-shot samples unpitched (loop mode 0; x86 0x33F51) */
    m->fixed = v->channel == 9 && !v->sample.transwave && (v->sample.flags & 7) < 2;
    if (m->fixed) m->inc = 0x10000;
}

/* The driver's current channel; a voice exists only after a note-on, which
 * sets it, so the fallback is never used */
static const channel *cur_channel(const ecw_synth *s, const voice *v)
{
    return &s->ch[s->cur >= 0 ? (unsigned)s->cur : v->channel];
}

/* Delayed start (x86 0x3451E): one amplitude envelope step, then play */
static void voice_start(ecw_synth *s, unsigned i)
{
    voice *v = &s->v[i];
    if (env_tick(&v->env[2])) {
        env_next(&v->env[2], &v->patch.env[ECW_ENV_AMP], cur_channel(s, v));
        if (v->env[2].stage == ST_DECAY1) v->priority = 0;
    }
    mixer_start(s, i);
    v->delayed = 0;
    v->start_pending = 0;
}

/* notto_start_fast_rampdown (x86 0x33E11): fade the slot out over one block */
static void fast_rampdown(ecw_synth *s, unsigned i)
{
    mix_voice *m = &s->m[i];
    m->ramp = (GAIN_MIN - m->gain) >> 8;
    m->ramp_pending = 1;
    m->killing = 1;
    m->bus = 2;    /* the flag update also sets the pan bits to the center */
}

/* free_voice (x86 0x33AD1) */
static void voice_free(ecw_synth *s, unsigned i)
{
    s->v[i].used = 0;
    s->v[i].age = 0;
    fast_rampdown(s, i);
}

/* env_update_transwave (x86 0x355EE): choose the wave from the wave envelope */
static void voice_transwave(ecw_synth *s, unsigned i)
{
    voice *v = &s->v[i];
    env_state *e = &v->env[1];
    long idx;
    if (e->stage == ST_ATTACK || e->tw_step == 0) return;
    idx = (long)e->tw_count - (long)((uint32_t)e->level / e->tw_step) - 1;
    if (idx < 0) idx = 0;
    if (idx > (long)e->tw_count - 1) idx = (long)e->tw_count - 1;
    if ((unsigned)idx != e->tw_index) {
        uint32_t len = e->tw_end - e->tw_loop_start;
        s->m[i].loop_base = e->tw_loop_start + (uint32_t)idx * len;
        s->m[i].loop_len16 = len << 4;
        e->tw_index = (unsigned)idx;
    }
}

/* Per-block voice update (x86 0x342F9) */
static void voice_update(ecw_synth *s, unsigned i)
{
    voice *v = &s->v[i];
    channel *c = &s->ch[v->channel];
    const channel *cur = cur_channel(s, v);

    if (v->patch.pitch_env_depth && env_tick(&v->env[0]))
        env_next(&v->env[0], &v->patch.env[ECW_ENV_PITCH], cur);
    if (v->transwave) {
        if (env_tick(&v->env[1])) env_next(&v->env[1], &v->patch.env[ECW_ENV_WAVE], cur);
        voice_transwave(s, i);
    }
    if (env_tick(&v->env[2])) {
        env_state *e = &v->env[2];
        if (e->target == 0 && e->stage != ST_FADE && e->stage != ST_ATTACK) e->stage = ST_RELEASE;
        env_next(e, &v->patch.env[ECW_ENV_AMP], cur);
        if (e->stage == ST_DECAY1) v->priority = 0;
    }
    lfo_tick(&v->lfo, c->cc[1]);
    voice_compute(s, v);
    voice_to_mixer(s, i);
    if (v->env[2].stage == ST_OFF) voice_free(s, i);
    if (v->age < 0xFFFF) v->age++;
}

/* Voice priority scan of alloc_voice: the lowest priority wins; among equal
 * priorities the higher age wins. As in the driver, finding a lower priority
 * does not reset the best age. */
typedef struct { int pick; int prio; unsigned age; } prio_scan;

static void prio_consider(prio_scan *ps, const voice *v, int i)
{
    if (v->priority > ps->prio) return;
    if (v->priority == ps->prio) {
        if (v->age <= ps->age) return;
        ps->age = v->age;
    } else {
        ps->prio = v->priority;
    }
    ps->pick = i;
}

/* alloc_voice (x86 0x33949) */
static int alloc_voice(ecw_synth *s)
{
    prio_scan ps = { -1, 0x7F80, 0 };
    int i, sounding = 0;

    /* with 24 or more voices sounding, cut off the best released one */
    for (i = 0; i < ECW_SYNTH_VOICES; i++) {
        if (!s->v[i].used || !s->m[i].active || s->m[i].killing) continue;
        sounding++;
        prio_consider(&ps, &s->v[i], i);
    }
    if (sounding >= 24 && ps.pick >= 0 && s->v[ps.pick].priority == PRIO_RELEASED)
        fast_rampdown(s, (unsigned)ps.pick);

    /* the first free voice, else steal by priority */
    ps.pick = -1;
    ps.prio = 0x7F80;
    ps.age = 0;
    for (i = 0; i < ECW_SYNTH_VOICES; i++) {
        if (!s->v[i].used) return i;
        prio_consider(&ps, &s->v[i], i);
    }
    if (ps.pick >= 0) fast_rampdown(s, (unsigned)ps.pick);
    return ps.pick;
}

/* EGS_setup (x86 0x345D9) for a new note */
static void voice_setup(ecw_synth *s, unsigned ch, unsigned key, unsigned vel, const ecw_voice_setup *vs)
{
    channel *c = &s->ch[ch];
    int i = alloc_voice(s);
    voice *v;
    ecw_patch *p;
    long amp;

    if (i < 0) return;
    v = &s->v[i];
    {
        /* The driver does not clear a voice it reuses: envelopes it does not
         * start, the LFO output and the pitch-envelope output keep the values
         * of the slot's previous note. */
        env_state e0 = v->env[0], e1 = v->env[1], e2 = v->env[2];
        lfo_state lfo = v->lfo;
        int16_t pe = v->pitch_env_out, gt = v->glide_target;
        memset(v, 0, sizeof(*v));
        v->env[0] = e0; v->env[1] = e1; v->env[2] = e2;
        v->lfo = lfo;
        v->pitch_env_out = pe;
        v->glide_target = gt;
    }
    if (ecw_get_patch(s->bank, vs->patch, &v->patch) != ECW_OK) return;
    if (ecw_get_sample(s->bank, vs->sample, &v->sample) != ECW_OK) return;
    p = &v->patch;
    v->used = 1;
    v->channel = ch;
    v->key = key;
    v->velocity = vel;
    v->layer = vs->layer;
    v->priority = 0x1A90;

    if (p->pitch_env_depth) {
        v->env[0].scale = (uint16_t)(((long)vel - 128) * (long)p->env[ECW_ENV_PITCH].velocity_to_level * 4 - 0x200);
        env_start(&v->env[0], &p->env[ECW_ENV_PITCH], c, vel, key);
    }
    v->env[2].scale = (uint16_t)(((long)vel - 128) * (long)p->env[ECW_ENV_AMP].velocity_to_level * 4 - 0x200);
    env_start(&v->env[2], &p->env[ECW_ENV_AMP], c, vel, key);
    lfo_start(&v->lfo, &p->lfo);

    if (v->sample.transwave) {
        env_state *e = &v->env[1];
        v->transwave = 1;
        e->scale = (uint16_t)(((long)vel - 128) * (long)p->env[ECW_ENV_WAVE].velocity_to_level * 4 - 0x200);
        env_start(e, &p->env[ECW_ENV_WAVE], c, vel, key);
        e->tw_count = (v->sample.flags & 0x7F) + 1;          /* env_transwave_set_param */
        e->tw_step = (uint32_t)e->scale * 127u / e->tw_count;
        e->tw_loop_start = v->sample.loop_start;
        e->tw_end = v->sample.end;
        e->tw_index = 0;
    }

    v->pitch = (int16_t)vs->pitch;
    v->glide_step = 0;

    amp = (long)v->layer.amplitude * AMP_DB + AMP_BASE;
    if (p->amp_key_mode == 1 && key < p->amp_key_center)
        amp += (long)(p->amp_key_center - key) * p->amp_key_slope * AMP_KEY;
    else if (p->amp_key_mode == 2 && key > p->amp_key_center)
        amp += (long)(key - p->amp_key_center) * p->amp_key_slope * AMP_KEY;
    v->amp_offset = (int32_t)amp;
    c->pan_mask |= 1u << (i & 31);    /* compute pan */
    v->env_gain = 0;
    voice_compute(s, v);

    if (v->layer.delay == 0) {
        if (!is_drum(c, ch) && s->m[i].gain >= GAIN_SILENT)
            v->start_pending = 1;    /* let the previous sound in this slot go first */
        else
            voice_start(s, (unsigned)i);
    } else {
        v->delayed = 1;
        v->delay = (int)v->layer.delay;
    }
}

/* Key bitmaps of a channel */
static int  key_test(const uint32_t *map, unsigned key) { return (map[key >> 5] >> (key & 31)) & 1; }
static void key_set(uint32_t *map, unsigned key) { map[key >> 5] |= 1u << (key & 31); }
static void key_clear(uint32_t *map, unsigned key) { map[key >> 5] &= ~(1u << (key & 31)); }

/* Key up for every voice on the key, released or not (x86 0x3180F, 0x342A6):
 * all three envelopes go into release with the note-on velocity. */
static void release_key(ecw_synth *s, unsigned ch, unsigned key)
{
    unsigned i;
    for (i = 0; i < ECW_SYNTH_VOICES; i++) {
        voice *v = &s->v[i];
        if (!v->used || v->channel != ch || v->key != key) continue;
        env_key_up(&v->env[0], &v->patch.env[ECW_ENV_PITCH], &s->ch[ch], v->velocity);
        env_key_up(&v->env[1], &v->patch.env[ECW_ENV_WAVE], &s->ch[ch], v->velocity);
        env_key_up(&v->env[2], &v->patch.env[ECW_ENV_AMP], &s->ch[ch], v->velocity);
        v->priority = PRIO_RELEASED;
    }
}

/* Cut every voice on the key (x86 0x33BAC, 0x33B01) */
static void silence_key(ecw_synth *s, unsigned ch, unsigned key)
{
    unsigned i;
    for (i = 0; i < ECW_SYNTH_VOICES; i++) {
        voice *v = &s->v[i];
        if (!v->used || v->channel != ch || v->key != key) continue;
        fast_rampdown(s, i);
        env_silence(&v->env[2]);
    }
}

/* Note-off (x86 0x31FFD) */
static void note_off(ecw_synth *s, unsigned ch, unsigned key)
{
    channel *c = &s->ch[ch];
    s->cur = (int)ch;
    key_clear(c->held, key);
    if (key_test(c->sostenuto, key)) return;
    if (c->cc[64] >= 64) key_set(c->sustained, key);
    else release_key(s, ch, key);
}

/* Sustain pedal up (x86 0x318CA) */
static void sustain_off(ecw_synth *s, unsigned ch)
{
    channel *c = &s->ch[ch];
    unsigned key;
    s->cur = (int)ch;
    for (key = 0; key < 128; key++)
        if (key_test(c->sustained, key)) release_key(s, ch, key);
    memset(c->sustained, 0, sizeof(c->sustained));
}

/* Sostenuto pedal up (x86 0x31935) */
static void sostenuto_off(ecw_synth *s, unsigned ch)
{
    channel *c = &s->ch[ch];
    unsigned key;
    s->cur = (int)ch;
    for (key = 0; key < 128; key++) {
        if (!key_test(c->sostenuto, key) || key_test(c->held, key)) continue;
        if (c->cc[64] >= 64) key_set(c->sustained, key);
        else release_key(s, ch, key);
    }
    memset(c->sostenuto, 0, sizeof(c->sostenuto));
}

/* All sound off (x86 0x31724): free every voice of the channel at once */
static void all_sound_off(ecw_synth *s, unsigned ch)
{
    unsigned i;
    for (i = 0; i < ECW_SYNTH_VOICES; i++)
        if (s->v[i].used && s->v[i].channel == ch) voice_free(s, i);
}

/* All notes off (x86 0x3207C) */
static void all_notes_off(ecw_synth *s, unsigned ch)
{
    channel *c = &s->ch[ch];
    unsigned key;
    sustain_off(s, ch);
    sostenuto_off(s, ch);
    for (key = 0; key < 128; key++)
        if (key_test(c->held, key)) note_off(s, ch, key);
}

/* Note-on (x86 0x3177F and the channel handler 0x349B9) */
static void note_on(ecw_synth *s, unsigned ch, unsigned key, unsigned vel)
{
    channel *c = &s->ch[ch];
    ecw_voice_setup vs[2];
    unsigned n, i;
    int drum = is_drum(c, ch);

    s->cur = (int)ch;
    if (c->cc[67] >= 64) vel = vel < 49 ? 15 : vel - 34;    /* soft pedal */
    key_set(c->held, key);
    n = ecw_note_on(s->bank, drum, c->bank, c->program, key, vel, vs);
    if (drum && n) {
        /* exclusive group, from the instrument's first layer: 0 cuts the
         * same key, otherwise the key last played in that group */
        ecw_instrument in;
        unsigned g = 0;
        if (ecw_get_instrument(s->bank, vs[0].instrument, &in) == ECW_OK) g = in.layer[0].group & 0xFF;
        if (g == 0) {
            silence_key(s, ch, key);
        } else {
            silence_key(s, ch, c->group_key[g & 7]);
            c->group_key[g & 7] = (unsigned char)key;
        }
    }
    for (i = 0; i < n; i++) voice_setup(s, ch, key, vel, &vs[i]);
    key_clear(c->sustained, key);
}

/* Reset all controllers (x86 0x33BDD). Playing voices keep their volume
 * and pan until something else updates them, as in the driver. */
static void channel_reset_controllers(channel *c)
{
    memset(c->cc, 0, sizeof(c->cc));
    c->cc[7] = 100;
    c->cc[10] = 64;
    c->cc[11] = 127;
    c->cc[72] = c->cc[73] = 64;
    c->cc[91] = 24;
    c->cc[100] = c->cc[101] = 127;
    c->bend = 0;
    c->bend_range = 2;
    c->data_to_bend = 0;
}

/* Channel start-up state (x86 0x33D42) */
static void channel_init(channel *c)
{
    memset(c, 0, sizeof(*c));
    channel_reset_controllers(c);
}

/* Control change (x86 0x320F1) */
static void controller(ecw_synth *s, unsigned ch, unsigned cc, unsigned val)
{
    channel *c = &s->ch[ch];
    c->cc[cc] = (unsigned char)val;
    switch (cc) {
    case 0: c->bank = val; break;
    case 32: if (val) c->bank = val; break;
    case 6: if (c->data_to_bend) c->bend_range = val; break;
    case 7: case 10: case 11: c->pan_mask = 0xFFFFFFFFu; break;
    case 64: if (val < 64) sustain_off(s, ch); break;
    case 66:
        if (val < 64) sostenuto_off(s, ch);
        else {    /* x86 0x319DA */
            s->cur = (int)ch;
            memcpy(c->sostenuto, c->held, sizeof(c->held));
        }
        break;
    case 98: case 99:    /* NRPN: selects parameters this synth does not use */
        if (c->cc[99] == 1) c->data_to_bend = 0;
        break;
    case 100: case 101:  /* RPN 0 is the bend range; 1 and 2 (tuning) are not used */
        c->data_to_bend = c->cc[101] == 0 && c->cc[100] == 0;
        break;
    case 120: case 124: case 125: case 126: case 127: all_sound_off(s, ch); break;
    case 121: channel_reset_controllers(c); break;
    case 123: all_notes_off(s, ch); break;
    default: break;
    }
}

/* Pitch bend (x86 0x31A00): 1/256 semitone units */
static void pitch_bend(channel *c, unsigned lsb, unsigned msb)
{
    if (msb == 127) c->bend = w16((long)c->bend_range << 8);
    else c->bend = w16(((long)(lsb >> 5) + (long)msb * 4 - 256) * (long)c->bend_range);
}

void ecw_synth_midi(ecw_synth *s, unsigned status, unsigned d1, unsigned d2)
{
    unsigned ch = status & 15;
    d1 &= 127;
    d2 &= 127;
    switch (status & 0xF0) {
    case 0x80: note_off(s, ch, d1); break;
    case 0x90: if (d2) note_on(s, ch, d1, d2); else note_off(s, ch, d1); break;
    case 0xB0: controller(s, ch, d1, d2); break;
    case 0xC0: s->ch[ch].program = d1; break;
    case 0xE0: pitch_bend(&s->ch[ch], d1, d2); break;
    default: break;
    }
}

/* ------------------------------------------------------------------------
 * Mixer (x86 0x32380)
 * ------------------------------------------------------------------------ */

static float gain_float(int32_t bits)
{
    union { int32_t i; float f; } u;
    u.i = bits;
    return u.f;
}

static int16_t frame_at(const ecw_synth *s, uint32_t index)
{
    return index < s->frame_count ? s->frames[index] : 0;
}

static void mix_stop(mix_voice *m)
{
    m->active = 0;
    m->gain = GAIN_SILENT;
}

/* bus[n] += interpolated frame at the slot's position, times gain. Sums are
 * formed in double precision, as on the x87, and rounded to float when stored. */
static void mix_frame(const ecw_synth *s, const mix_voice *m, float *bus, int32_t gain)
{
    uint32_t i = m->base + (m->pos >> 16);
    double s0 = frame_at(s, i), s1 = frame_at(s, i + 1);
    double v = s0 + (s1 - s0) * (double)((m->pos >> 12) & 15) * 0.0625;
    *bus = (float)((double)*bus + v * (double)gain_float(gain));
}

/* One slot for one block (x86 0x32428-0x3257C). */
static void mix_voice_block(ecw_synth *s, mix_voice *m, float *bus)
{
    int32_t ramp = m->ramp_pending ? m->ramp : 0;
    uint32_t f;
    unsigned n, j;

    m->ramp_pending = 0;
    if (!m->active) goto rebase;
    if (m->gain <= GAIN_SILENT) {
        if (ramp < 0 || m->killing) {
            mix_stop(m);
            goto rebase;
        }
        if (ramp == 0) {
            /* inaudible: the position moves only when the block would cross
             * the end (a driver quirk: otherwise it is not stored) */
            uint32_t p = m->pos + (m->inc << 8);
            if ((p >> 12) >= m->end16) {
                if (!m->looped || m->fixed || m->loop_len16 == 0) {
                    mix_stop(m);
                    goto rebase;
                }
                p -= m->end16 << 12;
                m->end16 = m->loop_len16;
                m->base = m->loop_base;
                while ((p >> 12) >= m->end16) p -= m->end16 << 12;
                m->pos = p;
            }
            goto rebase;
        }
    }
    if (m->fixed) {
        /* channel 10 (0x34F80, 0x35415): raw frames at the start gain; the
         * ramp is ignored, so the sound plays to the end of the sample */
        uint32_t i = m->base + (m->pos >> 16);
        double g = gain_float(m->gain);
        if (((m->pos + (m->inc << 8)) >> 12) < m->end16) {
            for (n = 0; n < ECW_SYNTH_BLOCK; n++)
                bus[n] = (float)((double)bus[n] + (double)frame_at(s, i + n) * g);
            m->pos += 0x1000000;
        } else {
            long left = (long)(m->end16 >> 4) - (long)(m->pos >> 16);
            for (n = 0; (long)n < left && n < ECW_SYNTH_BLOCK; n++)
                bus[n] = (float)((double)bus[n] + (double)frame_at(s, i + n) * g);
            mix_stop(m);
        }
        goto rebase;
    }
    if (((m->pos + (m->inc << 8)) >> 12) < m->end16) {
        /* the whole block stays before the end (0x34E50, 0x34BA0) */
        for (n = 0; n < ECW_SYNTH_BLOCK; n++) {
            mix_frame(s, m, &bus[n], m->gain);
            m->pos += m->inc;
            m->gain += ramp;
        }
        goto rebase;
    }
    /* the block reaches the end (0x35055): groups of 8 frames */
    for (n = 0; n < ECW_SYNTH_BLOCK; n += 8) {
        if (((m->pos + (m->inc << 3)) >> 12) < m->end16) {
            /* a group that stays before the end. The driver stores the next
             * group's gain before it scales the first frame, so that frame
             * gets gain + 8 ramp steps; kept as is. */
            int32_t g = m->gain;
            for (j = 0; j < 8; j++) {
                mix_frame(s, m, &bus[n + j], j == 0 ? g + 8 * ramp : g + (int32_t)j * ramp);
                m->pos += m->inc;
            }
            m->gain = g + 8 * ramp;
            continue;
        }
        /* frame by frame, wrapping or stopping at the end */
        for (j = 0; j < 8; j++) {
            mix_frame(s, m, &bus[n + j], m->gain);
            m->pos += m->inc;
            m->gain += ramp;
            if ((m->pos >> 12) >= m->end16) {
                if (!m->looped) {
                    mix_stop(m);
                    goto rebase;
                }
                m->pos -= m->end16 << 12;
                m->end16 = m->loop_len16;
                m->base = m->loop_base;
            }
        }
    }
rebase:
    /* keep the position under one frame (x86 0x32555) */
    f = (m->pos >> 12) & 0xFFFF0;
    m->end16 -= f;
    m->base += f >> 4;
    m->pos &= 0xFFFF;
}

static int16_t clip16(int32_t v)
{
    return (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
}

static void mix_block(ecw_synth *s);

static void render_block(ecw_synth *s)
{
    unsigned i;

    /* voice callbacks, in voice order (x86 0x31F4C) */
    for (i = 0; i < ECW_SYNTH_VOICES; i++) {
        voice *v = &s->v[i];
        if (!v->used) {
            /* idle voice (0x338FC): a slot still fading out stops once its
             * gain is at or below 2^-15 */
            if (s->m[i].gain <= 0x38000000) s->m[i].active = 0;
            continue;
        }
        if (v->delayed) {
            v->delay = w16(v->delay - 11);
            if (v->delay <= 0) voice_start(s, i);
        } else if (v->start_pending) {
            voice_start(s, i);
        } else {
            voice_update(s, i);
        }
    }

    mix_block(s);
}

/* The mixer pass (x86 0x32380): all slots into the five pan buses, then the
 * buses to integer stereo and the effects. */
static void mix_block(ecw_synth *s)
{
    float (*bus)[ECW_SYNTH_BLOCK] = s->bus;
    unsigned i, n;

    memset(s->bus, 0, sizeof(s->bus));
    for (i = 0; i < ECW_SYNTH_VOICES; i++) {
        mix_voice_block(s, &s->m[i], bus[s->m[i].bus]);
    }
    /* a stopped one-shot slot frees its voice, whatever state it is in, and
     * is marked so this happens once (x86 0x31F76) */
    for (i = 0; i < ECW_SYNTH_VOICES; i++) {
        mix_voice *m = &s->m[i];
        if (m->active || (m->looped && !m->fixed)) continue;
        m->looped = 1;
        m->fixed = 0;
        voice_free(s, i);
    }
    /* five pan buses to integer stereo (x86 0x32605), summed in this order
     * and rounded to nearest as the x87 does */
    for (n = 0; n < ECW_SYNTH_BLOCK; n++) {
        double l = (((double)bus[3][n] * 0.25 + bus[1][n]) + bus[2][n]) + bus[0][n];
        double r = (((double)bus[1][n] * 0.25 + bus[3][n]) + bus[2][n]) + bus[4][n];
        s->mix[2 * n] = (int32_t)lrint(l);
        s->mix[2 * n + 1] = (int32_t)lrint(r);
    }
    /* chorus, then reverb, both fed with the output before effects (x86 0x32748) */
    if (s->chorus || s->reverb) {
        memcpy(s->dry, s->mix, sizeof(s->dry));
        if (s->chorus) ecw__fx_chorus(&s->fx, s->mix, s->dry, s->chorus);
        if (s->reverb) ecw__fx_reverb(&s->fx, s->mix, s->dry, s->reverb);
    }
    for (n = 0; n < ECW_SYNTH_BLOCK * 2; n++) s->block[n] = clip16(s->mix[n]);
    s->block_left = ECW_SYNTH_BLOCK;
}

void ecw_synth_render(ecw_synth *s, int16_t *out, size_t frames)
{
    while (frames) {
        size_t k;
        if (s->block_left == 0) render_block(s);
        k = s->block_left < frames ? s->block_left : frames;
        memcpy(out, s->block + 2 * (ECW_SYNTH_BLOCK - s->block_left), k * 2 * sizeof(int16_t));
        out += 2 * k;
        frames -= k;
        s->block_left -= (unsigned)k;
    }
}

/* ------------------------------------------------------------------------ */

void ecw_synth_reset(ecw_synth *s)
{
    unsigned i;
    memset(s->v, 0, sizeof(s->v));
    memset(s->m, 0, sizeof(s->m));
    for (i = 0; i < ECW_SYNTH_VOICES; i++) {    /* x86 0x3390B */
        env_init(&s->v[i].env[0]);
        env_init(&s->v[i].env[1]);
        env_init(&s->v[i].env[2]);
    }
    for (i = 0; i < 16; i++) channel_init(&s->ch[i]);
    ecw__fx_reset(&s->fx);
    s->cur = -1;
    s->block_left = 0;
}

void ecw_synth_set_effects(ecw_synth *s, int chorus, int reverb)
{
    s->chorus = chorus & 3;
    s->reverb = reverb & 3;
}

ecw_synth *ecw_synth_new(const ecw_bank *bank)
{
    ecw_synth *s = (ecw_synth *)calloc(1, sizeof(*s));
    if (!s) return NULL;
    s->bank = bank;
    s->frames = ecw_frames(bank);
    s->frame_count = ecw_get_info(bank)->frames;
    ecw_synth_reset(s);
    return s;
}

void ecw_synth_free(ecw_synth *s)
{
    free(s);
}

unsigned ecw_synth_active_voices(const ecw_synth *s)
{
    unsigned i, n = 0;
    for (i = 0; i < ECW_SYNTH_VOICES; i++) n += s->v[i].used != 0;
    return n;
}
