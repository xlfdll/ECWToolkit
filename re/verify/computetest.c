/* Runs the library's voice_compute on cases read from stdin (see compute.py).
 * Per case: slot pitch glide_target glide_step pitch_env_out amp_offset env_gain
 * dirty env0_level env0_stage env2_level env2_stage lfo_out lfo_depth pitch_env_depth
 * layer_pan cc7 cc10 cc11 bend pan_mask */
#ifdef _MSC_VER
#define _CRT_SECURE_NO_WARNINGS
#endif
#include "../../lib/src/ecw_synth.c"
#include <stdio.h>

int main(void)
{
    static ecw_synth s;
    long v[21];
    int k;
    for (;;) {
        voice *vo;
        channel *c = &s.ch[0];
        for (k = 0; k < 21; k++) if (scanf("%ld", &v[k]) != 1) return 0;
        memset(&s.v, 0, sizeof(s.v));
        memset(c, 0, sizeof(*c));
        vo = &s.v[v[0]];
        vo->channel = 0;
        vo->pitch = (int16_t)v[1]; vo->glide_target = (int16_t)v[2]; vo->glide_step = (int16_t)v[3];
        vo->pitch_env_out = (int16_t)v[4]; vo->amp_offset = (int32_t)v[5]; vo->env_gain = (int32_t)v[6];
        vo->dirty = (int)v[7];
        vo->env[0].level = (int32_t)v[8]; vo->env[0].stage = (int)v[9];
        vo->env[2].level = (int32_t)v[10]; vo->env[2].stage = (int)v[11];
        vo->lfo.out = (int16_t)v[12];
        vo->patch.lfo_pitch_depth = (int)v[13]; vo->patch.pitch_env_depth = (int)v[14];
        vo->layer.pan = (int)v[15];
        c->cc[7] = (unsigned char)v[16]; c->cc[10] = (unsigned char)v[17]; c->cc[11] = (unsigned char)v[18];
        c->bend = (int16_t)v[19]; c->pan_mask = (uint32_t)v[20];
        voice_compute(&s, vo);
        printf("%d %d %lu %d %ld %d %ld %lu\n", (int)vo->pitch, (int)vo->pitch_env_out, (unsigned long)vo->freq,
               vo->bus, (long)vo->env_gain, vo->dirty & 1, (long)vo->gain, (unsigned long)c->pan_mask);
    }
}
