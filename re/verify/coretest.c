/* Runs the library's envelope, LFO and pitch functions on test cases read
 * from stdin, one per line, and prints the resulting state (see core.py).
 * Includes ecw_synth.c directly to reach its internal functions. */
#ifdef _MSC_VER
#define _CRT_SECURE_NO_WARNINGS
#endif
#include "../../lib/src/ecw_synth.c"
#include <stdio.h>

static void read_env(env_state *e, ecw_envelope *p, channel *c, unsigned *vel, unsigned *key)
{
    int v[24], i;
    unsigned char b[14];
    for (i = 0; i < 24; i++) if (scanf("%d", &v[i]) != 1) exit(1);
    e->inc = v[0]; e->level = v[1]; e->target = v[2]; e->stage = v[3];
    e->scale = (uint16_t)v[4]; e->key_time = (int16_t)v[5];
    for (i = 0; i < 14; i++) b[i] = (unsigned char)v[6 + i];
    p->velocity_to_release = b[0] < 128 ? b[0] : b[0] - 256;
    for (i = 0; i < 4; i++) { p->time[i] = b[1 + 2 * i]; p->level[i] = b[2 + 2 * i]; }
    p->time_release = b[9]; p->velocity_to_level = b[10]; p->velocity_to_attack = b[11];
    p->key_to_time = b[12] < 128 ? b[12] : b[12] - 256; p->mode = b[13];
    c->cc[72] = (unsigned char)v[20]; c->cc[73] = (unsigned char)v[21];
    *vel = (unsigned)v[22]; *key = (unsigned)v[23];
}

int main(void)
{
    char fn[16];
    while (scanf("%15s", fn) == 1) {
        if (fn[0] == 'E') {   /* E op env... : op 0 start, 1 next, 2 release, 3 key up, 4 segment(time=key) */
            env_state e; ecw_envelope p; channel c; unsigned vel, key; int op;
            memset(&e, 0, sizeof(e)); memset(&c, 0, sizeof(c));
            if (scanf("%d", &op) != 1) return 1;
            read_env(&e, &p, &c, &vel, &key);
            if (op == 0) env_start(&e, &p, &c, vel, key);
            else if (op == 1) env_next(&e, &p, &c);
            else if (op == 2) env_release(&e, &p, &c, vel);
            else if (op == 3) env_key_up(&e, &p, &c, vel);
            else env_segment(&e, (int)(int16_t)key);
            printf("%ld %ld %ld %d %u %d\n", (long)e.inc, (long)e.level, (long)e.target, e.stage,
                   (unsigned)e.scale, (int)e.key_time);
        } else if (fn[0] == 'L') {   /* L init depth rate fade phase | L tick phase rate out depth ramp max mod */
            lfo_state l; int v[7], op, i;
            memset(&l, 0, sizeof(l));
            if (scanf("%d", &op) != 1) return 1;
            if (op == 0) {
                ecw_lfo p;
                for (i = 0; i < 4; i++) if (scanf("%d", &v[i]) != 1) return 1;
                p.depth = (unsigned)v[0]; p.rate = (unsigned)v[1]; p.fade_in = (unsigned)v[2]; p.phase = (unsigned)v[3];
                lfo_start(&l, &p);
            } else {
                for (i = 0; i < 7; i++) if (scanf("%d", &v[i]) != 1) return 1;
                l.phase = (uint16_t)v[0]; l.rate = (uint16_t)v[1]; l.out = (int16_t)v[2]; l.depth = (int16_t)v[3];
                l.ramp = (int16_t)v[4]; l.max = (int16_t)v[5];
                lfo_tick(&l, (unsigned)v[6]);
            }
            printf("%u %u %d %d %d %d\n", (unsigned)l.phase, (unsigned)l.rate, l.out, l.depth, l.ramp, l.max);
        } else if (fn[0] == 'P') {
            int p;
            if (scanf("%d", &p) != 1) return 1;
            printf("%lu\n", (unsigned long)ecw_pitch_to_freq(p));
        }
    }
    return 0;
}
