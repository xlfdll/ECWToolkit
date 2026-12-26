/* Shared between the library's source files; not part of the public API. */

#ifndef ECW_INTERNAL_H
#define ECW_INTERNAL_H

#include <stdint.h>

/* Driver FREQUENCY_TABLE entry i (0-1535): round(2048 * 2^(i/1536)) */
uint16_t ecw__freq_entry(int i);

/* Synth reverb and chorus state (ecw_fx.c), the driver's buffers */
typedef struct {
    /* chorus */
    int32_t ch_hist[768][2];
    int32_t ch_counter, ch_step, ch_offset;
    int     ch_toggle, ch_up;
    /* reverb */
    int32_t rv_a[256], rv_b[256], rv_c[256], rv_d[256], rv_e[256], rv_f[256];
    int32_t rv_x[0x400], rv_y[0xA00], rv_z[0x600], rv_w[0x1000];
    int32_t rv_l0[0xD00], rv_l3[0xB00], rv_l2[0xC00], rv_l1[0x800];
    int32_t rv_p0, rv_p1, rv_p2, rv_p3, rv_q0, rv_q1, rv_q2, rv_q3;
    int32_t rv_s40, rv_s44, rv_s48;
} ecw_fx;

void ecw__fx_reset(ecw_fx *fx);
/* out and dry: one block of 256 interleaved stereo frames */
void ecw__fx_chorus(ecw_fx *fx, int32_t *out, const int32_t *dry, int mode);
void ecw__fx_reverb(ecw_fx *fx, int32_t *out, const int32_t *dry, int mode);

#endif
