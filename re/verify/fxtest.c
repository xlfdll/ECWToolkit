/* Reads blocks: int32 chorus, int32 reverb, int32 dry[512]; writes int32 out[512] per block. */
#include <stdio.h>
#include <stdlib.h>
#include "ecw_internal.h"
int main(int argc, char **argv)
{
    static ecw_fx fx;
    if (argc < 3) { fprintf(stderr, "usage: fxtest IN.BIN OUT.BIN\n"); return 2; }
    FILE *in = fopen(argv[1], "rb"), *out = fopen(argv[2], "wb");
    int32_t hdr[2], dry[512], o[512];
    if (!in || !out) return 1;
    ecw__fx_reset(&fx);
    while (fread(hdr, 4, 2, in) == 2 && fread(dry, 4, 512, in) == 512) {
        int i;
        for (i = 0; i < 512; i++) o[i] = dry[i];
        if (hdr[0] & 3) ecw__fx_chorus(&fx, o, dry, hdr[0]);
        if (hdr[1] & 3) ecw__fx_reverb(&fx, o, dry, hdr[1]);
        fwrite(o, 4, 512, out);
    }
    fclose(out);
    return 0;
}
