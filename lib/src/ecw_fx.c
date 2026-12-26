/*
 * Synth reverb and chorus, translated from the x86 driver sbpci.sys
 * 5.12.01.5017 (DoRev at 0x32AA0, DoChor at 0x32860, ClearReverb 0x329C9,
 * ClearChorus 0x3280D). Both work on the synth's integer stereo output, one
 * 256-frame block at a time, with the driver's exact integer arithmetic.
 */

#include "ecw_internal.h"

#include <string.h>

/* 32-bit wrapping arithmetic and arithmetic right shift, as on x86 */
static int32_t add32(int32_t a, int32_t b) { return (int32_t)((uint32_t)a + (uint32_t)b); }
static int32_t sub32(int32_t a, int32_t b) { return (int32_t)((uint32_t)a - (uint32_t)b); }
static int32_t mul32(int32_t a, int32_t b) { return (int32_t)((uint32_t)a * (uint32_t)b); }
static int32_t neg32(int32_t a) { return (int32_t)(0u - (uint32_t)a); }
static int32_t asr(int32_t v, int n) { return v >= 0 ? v >> n : (int32_t)~(~(uint32_t)v >> n); }

void ecw__fx_reset(ecw_fx *fx)
{
    memset(fx, 0, sizeof(*fx));
    fx->ch_offset = -16;
    fx->ch_step = 1;
    fx->ch_toggle = 1;
    fx->ch_up = 1;
}

/* DoChor: a stereo delay of about 384 frames whose left and right read points
 * sweep in opposite directions. mode 1 or 3 halves (dry + wet); 2 adds. */
void ecw__fx_chorus(ecw_fx *fx, int32_t *out, const int32_t *dry, int mode)
{
    int32_t (*h)[2] = fx->ch_hist;    /* 768 frames: [0,256) and [256,512) two copies of block k-1 history, [512,768) last block */
    int n;
    for (n = 0; n < 256; n++) {
        int32_t f = fx->ch_counter & 0x1FF, a, b, v;
        h[256 + n][0] = h[512 + n][0];
        h[256 + n][1] = h[512 + n][1];
        h[512 + n][0] = dry[2 * n];
        h[512 + n][1] = dry[2 * n + 1];

        a = h[127 - fx->ch_offset + n][0];
        b = h[128 - fx->ch_offset + n][0];
        v = add32(out[2 * n], add32(asr(mul32(sub32(b, a), 0x1FF - f), 9), a));
        out[2 * n] = (mode & 1) ? asr(v, 1) : v;

        a = h[128 + fx->ch_offset + n][1];
        b = h[129 + fx->ch_offset + n][1];
        v = add32(out[2 * n + 1], add32(asr(mul32(sub32(b, a), f), 9), a));
        out[2 * n + 1] = (mode & 1) ? asr(v, 1) : v;

        h[n][0] = h[256 + n][0];
        h[n][1] = h[256 + n][1];
        fx->ch_counter = add32(fx->ch_counter, fx->ch_step);
    }
    fx->ch_toggle = fx->ch_toggle == 0;
    if (fx->ch_counter & ~0x3FFF) {
        if (fx->ch_up) {
            fx->ch_counter--;
            fx->ch_step = -1;
            fx->ch_up = 0;
        } else {
            fx->ch_counter++;
            fx->ch_step = 1;
            fx->ch_up = 1;
        }
    } else if (fx->ch_toggle) {
        fx->ch_offset += fx->ch_step;
    }
}

/* out[j] += line[(start + j) mod size] for one channel of a block */
static void tap(int32_t *out, const int32_t *line, int32_t size, int32_t pos, int32_t offset)
{
    int32_t start = pos + offset, j;
    if (start < 0) start += size;
    for (j = 0; j < 256; j++) {
        int32_t k = start + j;
        if (k >= size) k -= size;
        out[2 * j] = add32(out[2 * j], line[k]);
    }
}

/* DoRev: mode 1-3 sets the input level (shift 5, 4, 3). */
void ecw__fx_reverb(ecw_fx *fx, int32_t *out, const int32_t *dry, int mode)
{
    int shift = 6 - (mode & 3), n;
    int32_t *A = fx->rv_a, *B = fx->rv_b, *C = fx->rv_c, *D = fx->rv_d, *E = fx->rv_e, *F = fx->rv_f;

    /* diffusion: allpass filters of 103, 77, 256 and 203 frames on the mono input */
    for (n = 0; n < 256; n++) {
        int i1 = (153 + n) & 255, i2 = (179 + n) & 255, i3 = (53 + n) & 255;
        int32_t x = asr(add32(dry[2 * n], dry[2 * n + 1]), shift);
        int32_t s = add32(add32(asr(x, 3), x), asr(fx->rv_s40, 2));
        int32_t e1, e2, e3, old, t, v;
        e1 = add32(asr(sub32(B[i1], s), 1), A[i1]);
        A[n] = s;
        fx->rv_s40 = s;
        e2 = asr(sub32(C[i2], e1), 1);
        B[n] = e1;
        e2 = add32(e2, B[i2]);
        old = C[n];
        C[n] = e2;
        t = sub32(D[n], e2);
        t = sub32(t, asr(t, 2));
        v = add32(old, t);
        e3 = asr(sub32(E[i3], v), 1);
        D[n] = v;
        e3 = add32(e3, D[i3]);
        F[n] = e3;
        E[n] = e3;
    }

    /* two loops: allpass, delay line, low-pass, allpass, delay line */
    for (n = 0; n < 256; n++) {
        int32_t *x = fx->rv_x + fx->rv_q0 + 2 * n, *y = fx->rv_y + fx->rv_q1 + 2 * n;
        int32_t *z = fx->rv_z + fx->rv_q2 + 2 * n, *w = fx->rv_w + fx->rv_q3 + 2 * n;
        int32_t *p1 = fx->rv_l1 + fx->rv_p1 + n, *p0 = fx->rv_l0 + fx->rv_p0 + n;
        int32_t *p3 = fx->rv_l3 + fx->rv_p3 + n, *p2 = fx->rv_l2 + fx->rv_p2 + n;
        int32_t c, a, g;

        c = add32(asr(*p1, 1), F[n]);
        a = add32(asr(add32(x[1], c), 1), x[0]);
        x[0] = c;
        a = neg32(a);
        x[1] = a;
        c = *p0;
        *p0 = a;
        c = add32(c, asr(sub32(fx->rv_s44, c), 2));
        fx->rv_s44 = c;
        g = add32(asr(add32(asr(c, 2), c), 1), asr(c, 5));
        a = add32(asr(sub32(y[1], g), 1), y[0]);
        y[0] = g;
        y[1] = a;

        c = *p3;
        *p3 = a;
        c = add32(asr(c, 1), F[n]);
        a = add32(asr(add32(z[1], c), 1), z[0]);
        z[0] = c;
        a = neg32(a);
        z[1] = a;
        c = *p2;
        *p2 = a;
        c = add32(c, asr(sub32(fx->rv_s48, c), 2));
        fx->rv_s48 = c;
        g = add32(asr(add32(asr(c, 2), c), 1), asr(c, 4));
        a = add32(asr(sub32(w[1], g), 1), w[0]);
        w[0] = g;
        w[1] = a;
        *p1 = a;
    }

    /* output taps */
    tap(out, fx->rv_l0, 0xD00, fx->rv_p0, -0xAFC);
    tap(out, fx->rv_l0, 0xD00, fx->rv_p0, -0x14A);
    tap(out, fx->rv_l3, 0xB00, fx->rv_p3, -0x6F2);
    tap(out, fx->rv_l3, 0xB00, fx->rv_p3, -0x42);
    tap(out, fx->rv_l2, 0xC00, fx->rv_p2, -0x71C);
    tap(out, fx->rv_l2, 0xC00, fx->rv_p2, -0x3D4);
    tap(out, fx->rv_l1, 0x800, fx->rv_p1, -0x6A8);
    tap(out, fx->rv_l1, 0x800, fx->rv_p1, 0);
    tap(out + 1, fx->rv_l0, 0xD00, fx->rv_p0, -0xAFC);
    tap(out + 1, fx->rv_l0, 0xD00, fx->rv_p0, -0x57E);
    tap(out + 1, fx->rv_l3, 0xB00, fx->rv_p3, -0x6F2);
    tap(out + 1, fx->rv_l3, 0xB00, fx->rv_p3, -0x4C);
    tap(out + 1, fx->rv_l2, 0xC00, fx->rv_p2, -0x71C);
    tap(out + 1, fx->rv_l2, 0xC00, fx->rv_p2, -0xF4);
    tap(out + 1, fx->rv_l1, 0x800, fx->rv_p1, -0x6A8);
    tap(out + 1, fx->rv_l1, 0x800, fx->rv_p1, 0);

    if ((fx->rv_p0 += 256) >= 0xD00) fx->rv_p0 = 0;
    if ((fx->rv_p3 += 256) >= 0xB00) fx->rv_p3 = 0;
    if ((fx->rv_p2 += 256) >= 0xC00) fx->rv_p2 = 0;
    if ((fx->rv_p1 += 256) >= 0x800) fx->rv_p1 = 0;
    if ((fx->rv_q0 += 0x200) >= 0x200) fx->rv_q0 = 0;
    if ((fx->rv_q1 += 0x200) >= 0x500) fx->rv_q1 = 0;
    if ((fx->rv_q2 += 0x200) >= 0x300) fx->rv_q2 = 0;
    if ((fx->rv_q3 += 0x200) >= 0x800) fx->rv_q3 = 0;
}
