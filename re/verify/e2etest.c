/* Renders MIDI events through the library, block by block (see e2e.py).
 * Usage: e2etest BANK.ECW [CHORUS REVERB] < events; each line "BLOCK STATUS DATA1 DATA2"
 * (events before block BLOCK is rendered), last line "END BLOCKS".
 * Prints the 512 integer output values of each block. */
#ifdef _MSC_VER
#define _CRT_SECURE_NO_WARNINGS
#endif
#include "../../lib/src/ecw_synth.c"
#include <stdio.h>

int main(int argc, char **argv)
{
    ecw_bank *bank;
    ecw_synth *s;
    char err[256], word[16];
    long next_block = -1, blocks = 0, b, st = 0, d1 = 0, d2 = 0;
    int k, have = 0;
    if (argc < 2 || ecw_open_file(argv[1], &bank, err, sizeof(err)) != ECW_OK) return 1;
    s = ecw_synth_new(bank);
    if (!s) return 1;
    if (argc >= 4) ecw_synth_set_effects(s, atoi(argv[2]), atoi(argv[3]));
    for (b = 0;; b++) {
        if (!have) {
            if (scanf("%15s", word) != 1) return 1;
            if (word[0] == 'E') {
                if (scanf("%ld", &blocks) != 1) return 1;
                next_block = -1;
            } else {
                next_block = atol(word);
                if (scanf("%ld %ld %ld", &st, &d1, &d2) != 3) return 1;
            }
            have = 1;
        }
        while (have && next_block >= 0 && next_block <= b) {
            ecw_synth_midi(s, (unsigned)st, (unsigned)d1, (unsigned)d2);
            have = 0;
            if (scanf("%15s", word) != 1) return 1;
            if (word[0] == 'E') {
                if (scanf("%ld", &blocks) != 1) return 1;
                next_block = -1;
            } else {
                next_block = atol(word);
                if (scanf("%ld %ld %ld", &st, &d1, &d2) != 3) return 1;
            }
            have = 1;
        }
        if (next_block < 0 && b >= blocks) break;
        render_block(s);
        for (k = 0; k < 512; k++) printf("%ld ", (long)s->mix[k]);
        printf("\n");
    }
    return 0;
}
