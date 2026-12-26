/* Runs the library's alloc_voice on states read from stdin (see alloc.py).
 * Per case: 128 lines "used priority age active killing gain"; prints the
 * chosen voice and the voices that were sent into a fast ramp-down. */
#ifdef _MSC_VER
#define _CRT_SECURE_NO_WARNINGS
#endif
#include "../../lib/src/ecw_synth.c"
#include <stdio.h>

int main(void)
{
    static ecw_synth s;
    int i, pick, v[6];
    for (;;) {
        memset(&s, 0, sizeof(s));
        for (i = 0; i < ECW_SYNTH_VOICES; i++) {
            if (scanf("%d %d %d %d %d %d", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) != 6) return 0;
            s.v[i].used = v[0]; s.v[i].priority = (int16_t)v[1]; s.v[i].age = (uint16_t)v[2];
            s.m[i].active = v[3]; s.m[i].killing = v[4]; s.m[i].gain = v[5];
        }
        pick = alloc_voice(&s);
        printf("%d", pick);
        for (i = 0; i < ECW_SYNTH_VOICES; i++) if (s.m[i].ramp_pending) printf(" %d", i);
        printf("\n");
    }
}
