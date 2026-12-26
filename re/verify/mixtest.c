/* Runs the library's mixer pass on slot states read from stdin (see mix.py).
 * Input: FRAMES COUNT, the frames, BLOCKS, then per slot "active looped
 * killing bus base end16 pos inc loop_base loop_len16 gain ramp pending".
 * Prints, per block, the 512 output values and then every slot's state. */
#ifdef _MSC_VER
#define _CRT_SECURE_NO_WARNINGS
#endif
#include "../../lib/src/ecw_synth.c"
#include <stdio.h>

int main(void)
{
    static ecw_synth s;
    static int16_t frames[1 << 20];
    long count, i, blocks, b, v[13];
    int k;
    if (scanf("%ld", &count) != 1 || count > (1 << 20)) return 1;
    for (i = 0; i < count; i++) { long x; if (scanf("%ld", &x) != 1) return 1; frames[i] = (int16_t)x; }
    s.frames = frames;
    s.frame_count = (size_t)count;
    if (scanf("%ld", &blocks) != 1) return 1;
    for (i = 0; i < ECW_SYNTH_VOICES; i++) {
        mix_voice *m = &s.m[i];
        for (k = 0; k < 13; k++) if (scanf("%ld", &v[k]) != 1) return 1;
        m->active = (int)v[0]; m->looped = (int)v[1]; m->killing = (int)v[2]; m->bus = (int)v[3];
        m->base = (uint32_t)v[4]; m->end16 = (uint32_t)v[5]; m->pos = (uint32_t)v[6]; m->inc = (uint32_t)v[7];
        m->loop_base = (uint32_t)v[8]; m->loop_len16 = (uint32_t)v[9];
        m->gain = (int32_t)v[10]; m->ramp = (int32_t)v[11]; m->ramp_pending = (int)v[12];
    }
    for (b = 0; b < blocks; b++) {
        mix_block(&s);
        for (k = 0; k < 512; k++) printf("%ld ", (long)s.mix[k]);
        printf("\n");
        for (i = 0; i < ECW_SYNTH_VOICES; i++) {
            mix_voice *m = &s.m[i];
            printf("%d %lu %lu %lu %ld\n", m->active, (unsigned long)m->base, (unsigned long)m->end16,
                   (unsigned long)m->pos, (long)m->gain);
        }
    }
    return 0;
}
