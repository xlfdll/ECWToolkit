/*
 * ecwrender - render a Standard MIDI File through an ECW bank to a WAV file,
 * using the AudioPCI synth model in lib/ (22050 Hz, 16-bit stereo).
 */

#ifdef _MSC_VER
#define _CRT_SECURE_NO_WARNINGS
#endif

#include "ecw.h"
#include "ecw_synth.h"
#include "smf.h"
#include "version.h"

#include <stdio.h>
#include <stdlib.h>

#define MAX_SECONDS 3600.0    /* longer songs are cut, so a damaged file cannot fill the disk */

static void put16(FILE *f, unsigned v) { fputc((int)(v & 255), f); fputc((int)((v >> 8) & 255), f); }
static void put32(FILE *f, unsigned long v) { put16(f, (unsigned)(v & 0xFFFF)); put16(f, (unsigned)(v >> 16)); }

static void wav_header(FILE *f, unsigned long frames)
{
    unsigned long bytes = frames * 4;
    fwrite("RIFF", 1, 4, f);
    put32(f, 36 + bytes);
    fwrite("WAVEfmt ", 1, 8, f);
    put32(f, 16);
    put16(f, 1);
    put16(f, 2);
    put32(f, ECW_SYNTH_RATE);
    put32(f, ECW_SYNTH_RATE * 4UL);
    put16(f, 4);
    put16(f, 16);
    fwrite("data", 1, 4, f);
    put32(f, bytes);
}

static int write_frames(FILE *f, const int16_t *buf, size_t frames)
{
    size_t i;
    for (i = 0; i < frames * 2; i++) put16(f, (unsigned)(uint16_t)buf[i]);
    return !ferror(f);
}

int main(int argc, char **argv)
{
    ecw_bank *bank;
    ecw_synth *synth;
    smf_song ev;
    size_t i;
    int failed;
    char err[256];
    double tail = 2.0;
    unsigned long frames_done = 0;
    int16_t buf[ECW_SYNTH_BLOCK * 2];
    FILE *out;
    int a = 1, chorus = 0, reverb = 0;
    const char *bank_path, *midi_path, *wav_path;

    for (; a + 1 < argc && argv[a][0] == '-' && argv[a][1] && !argv[a][2]; a += 2) {
        int v = atoi(argv[a + 1]);
        if (argv[a][1] == 'r' && v >= 0 && v <= 3) reverb = v;
        else if (argv[a][1] == 'c' && v >= 0 && v <= 3) chorus = v;
        else if (argv[a][1] == 't' && atof(argv[a + 1]) >= 0) tail = atof(argv[a + 1]);
        else {
            fprintf(stderr, "ecwrender: bad option %s %s\n", argv[a], argv[a + 1]);
            return 2;
        }
    }
    if (argc - a != 3) {
        printf("ecwrender - Render a MIDI File Through an AudioPCI Bank\nVersion " ECW_TOOLS_VERSION "\n" ECW_TOOLS_COPYRIGHT "\n\n"
               "Usage: ecwrender [-r REVERB] [-c CHORUS] [-t TAIL] BANK.ECW INPUT.MID OUTPUT.WAV\n\n"
               "  -r 0-3   synth reverb: off (default), or input level 1-3\n"
               "  -c 0-3   synth chorus: off (default); 1 = mixed half and half, 2 = added\n"
               "  -t SEC   keep rendering this long after the last event (default 2)\n\n"
               "Output: 22050 Hz 16-bit stereo, the synth's native format.\n");
        return argc == 1 ? 0 : 2;
    }
    bank_path = argv[a];
    midi_path = argv[a + 1];
    wav_path = argv[a + 2];
    if (ecw_open_file(bank_path, &bank, err, sizeof(err)) != ECW_OK) {
        fprintf(stderr, "ecwrender: %s\n", err);
        return 1;
    }
    if (!smf_load(midi_path, &ev, err, sizeof(err))) {
        fprintf(stderr, "ecwrender: %s\n", err);
        ecw_close(bank);
        return 1;
    }
    synth = ecw_synth_new(bank);
    if (synth) ecw_synth_set_effects(synth, chorus, reverb);
    out = fopen(wav_path, "wb");
    if (!synth || !out) {
        fprintf(stderr, "ecwrender: %s\n", !synth ? "out of memory" : "cannot create the output file");
        if (out) fclose(out);
        ecw_synth_free(synth);
        ecw_close(bank);
        smf_free(&ev);
        return 1;
    }
    wav_header(out, 0);

    for (i = 0; i <= ev.n; i++) {
        unsigned long target;
        if (i < ev.n && ev.e[i].time > MAX_SECONDS) {
            fprintf(stderr, "warning: stopping at %.0f seconds; the rest of the file is ignored\n", MAX_SECONDS);
            ev.n = i;    /* this pass becomes the final tail */
        }
        if (i < ev.n) {
            target = (unsigned long)(ev.e[i].time * ECW_SYNTH_RATE + 0.5);
        } else {
            target = frames_done + (unsigned long)(tail * ECW_SYNTH_RATE);
        }
        while (frames_done < target) {
            size_t k = target - frames_done;
            if (k > ECW_SYNTH_BLOCK) k = ECW_SYNTH_BLOCK;
            ecw_synth_render(synth, buf, k);
            if (!write_frames(out, buf, k)) break;
            frames_done += (unsigned long)k;
        }
        if (i < ev.n) ecw_synth_midi(synth, ev.e[i].status, ev.e[i].d1, ev.e[i].d2);
    }

    if (fseek(out, 0, SEEK_SET) == 0) wav_header(out, frames_done);
    failed = ferror(out) != 0;
    if (fclose(out) != 0) failed = 1;
    printf("%s: %lu events, %.1f seconds\n", wav_path, (unsigned long)ev.n, frames_done / (double)ECW_SYNTH_RATE);
    ecw_synth_free(synth);
    ecw_close(bank);
    smf_free(&ev);
    if (failed) {
        fprintf(stderr, "ecwrender: error writing %s\n", wav_path);
        return 1;
    }
    return 0;
}
