/*
 * ecwtool - inspect AudioPCI wavetable banks (.ECW) and export their samples.
 */

#ifdef _MSC_VER
#define _CRT_SECURE_NO_WARNINGS
#endif

#include "ecw.h"
#include "ecw_voice.h"
#include "version.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *gm_names[128] = {
    "Acoustic Grand Piano", "Bright Acoustic Piano", "Electric Grand Piano", "Honky-tonk Piano",
    "Electric Piano 1", "Electric Piano 2", "Harpsichord", "Clavinet", "Celesta", "Glockenspiel",
    "Music Box", "Vibraphone", "Marimba", "Xylophone", "Tubular Bells", "Dulcimer", "Drawbar Organ",
    "Percussive Organ", "Rock Organ", "Church Organ", "Reed Organ", "Accordion", "Harmonica",
    "Tango Accordion", "Acoustic Guitar (nylon)", "Acoustic Guitar (steel)", "Electric Guitar (jazz)",
    "Electric Guitar (clean)", "Electric Guitar (muted)", "Overdriven Guitar", "Distortion Guitar",
    "Guitar Harmonics", "Acoustic Bass", "Electric Bass (finger)", "Electric Bass (pick)",
    "Fretless Bass", "Slap Bass 1", "Slap Bass 2", "Synth Bass 1", "Synth Bass 2", "Violin", "Viola",
    "Cello", "Contrabass", "Tremolo Strings", "Pizzicato Strings", "Orchestral Harp", "Timpani",
    "String Ensemble 1", "String Ensemble 2", "Synth Strings 1", "Synth Strings 2", "Choir Aahs",
    "Voice Oohs", "Synth Voice", "Orchestra Hit", "Trumpet", "Trombone", "Tuba", "Muted Trumpet",
    "French Horn", "Brass Section", "Synth Brass 1", "Synth Brass 2", "Soprano Sax", "Alto Sax",
    "Tenor Sax", "Baritone Sax", "Oboe", "English Horn", "Bassoon", "Clarinet", "Piccolo", "Flute",
    "Recorder", "Pan Flute", "Blown Bottle", "Shakuhachi", "Whistle", "Ocarina", "Lead 1 (square)",
    "Lead 2 (sawtooth)", "Lead 3 (calliope)", "Lead 4 (chiff)", "Lead 5 (charang)", "Lead 6 (voice)",
    "Lead 7 (fifths)", "Lead 8 (bass + lead)", "Pad 1 (new age)", "Pad 2 (warm)", "Pad 3 (polysynth)",
    "Pad 4 (choir)", "Pad 5 (bowed)", "Pad 6 (metallic)", "Pad 7 (halo)", "Pad 8 (sweep)",
    "FX 1 (rain)", "FX 2 (soundtrack)", "FX 3 (crystal)", "FX 4 (atmosphere)", "FX 5 (brightness)",
    "FX 6 (goblins)", "FX 7 (echoes)", "FX 8 (sci-fi)", "Sitar", "Banjo", "Shamisen", "Koto",
    "Kalimba", "Bagpipe", "Fiddle", "Shanai", "Tinkle Bell", "Agogo", "Steel Drums", "Woodblock",
    "Taiko Drum", "Melodic Tom", "Synth Drum", "Reverse Cymbal", "Guitar Fret Noise", "Breath Noise",
    "Seashore", "Bird Tweet", "Telephone Ring", "Helicopter", "Applause", "Gunshot"
};

static void usage(void)
{
    printf("ecwtool - Inspect AudioPCI Wavetable Banks\nVersion " ECW_TOOLS_VERSION "\n" ECW_TOOLS_COPYRIGHT "\n\n"
           "Usage:\n"
           "  ecwtool info FILE                 Header and table summary\n"
           "  ecwtool programs FILE             Melodic program maps\n"
           "  ecwtool drums FILE                Drum kit maps\n"
           "  ecwtool instrument FILE INDEX     One instrument with its patches and samples\n"
           "  ecwtool samples FILE              All sample headers\n"
           "  ecwtool note FILE BANK PROGRAM KEY [VELOCITY [drum]]\n"
           "                                    Voices a note-on starts, with sample and pitch\n"
           "  ecwtool export FILE DIR [RATE]    Write every sample header as DIR/sNNN.wav\n"
           "                                    (RATE defaults to the synth's 22050 Hz)\n");
}

static unsigned parse_uint(const char *s)
{
    return (unsigned)strtoul(s, NULL, 0);
}

static void print_layer(const ecw_bank *b, const ecw_layer *l, const char *indent)
{
    ecw_patch p;
    unsigned s;

    printf("%spatch %u: amp %d, pan %d, tune %+d/%+d, delay %u, group %u\n", indent, l->patch,
           l->amplitude, l->pan, l->coarse_tune, l->fine_tune, l->delay, l->group);
    if (ecw_get_patch(b, l->patch, &p) != ECW_OK) {
        printf("%s  (patch index out of range)\n", indent);
        return;
    }
    s = ecw_find_sample(b, &p, 0);
    printf("%s  category %u, checksum 0x%04X -> sample headers ", indent, p.sample_ref, p.checksum);
    if (s == ECW_NONE) printf("none");
    while (s != ECW_NONE) {
        ecw_sample sm;
        if (ecw_get_sample(b, s, &sm) != ECW_OK) break;
        printf("%u [<=%u]", s, sm.max_note);
        if (sm.max_note >= 127) break;
        printf(", ");
        s++;
    }
    printf("\n");
}

static void print_instrument(const ecw_bank *b, unsigned index, const char *indent, int depth)
{
    ecw_instrument in;
    unsigned i;
    static const char *subs[] = { "mono", "stereo", "key split", "velocity split" };

    if (ecw_get_instrument(b, index, &in) != ECW_OK) {
        printf("%sinstrument %u: out of range\n", indent, index);
        return;
    }
    if (in.type == ECW_INST_SAMPLE) {
        printf("%sinstrument %u: %s", indent, index, in.sub <= 3 ? subs[in.sub] : "unknown sub-type (silent)");
        if (in.sub == ECW_SUB_KEY_SPLIT) printf(", layer 2 above key %u", in.split);
        if (in.sub == ECW_SUB_VEL_SPLIT) printf(", layer 2 above velocity %u", in.split);
        printf("\n");
        for (i = 0; i < 2; i++)
            if (in.layer[i].used) {
                char ind[64];
                snprintf(ind, sizeof(ind), "%s  ", indent);
                print_layer(b, &in.layer[i], ind);
            }
    } else if (in.type == ECW_INST_REGIONS) {
        printf("%sinstrument %u: regions by %s\n", indent, index, in.by_velocity ? "velocity" : "key");
        for (i = 0; i < in.region_count; i++) {
            printf("%s  %s <= %u:\n", indent, in.by_velocity ? "velocity" : "key", in.region[i].max);
            if (depth < 2) {
                char ind[64];
                snprintf(ind, sizeof(ind), "%s    ", indent);
                print_instrument(b, in.region[i].instrument, ind, depth + 1);
            }
            if (in.region[i].max >= 127) break;
        }
    } else {
        printf("%sinstrument %u: unknown type %d\n", indent, index, in.type);
    }
}

static int cmd_info(const ecw_bank *b)
{
    const ecw_info *in = ecw_get_info(b);
    printf("Copyright      : %s\n", in->copyright);
    printf("Name           : %s\n", in->name);
    printf("Internal name  : %s\n", in->filename);
    if (in->description[0]) printf("Description    : %s\n", in->description);
    printf("File size      : %lu bytes\n", (unsigned long)in->file_size);
    printf("Layout         : %s\n", in->sample_pad ? "v3 (aligned, padded)" : "v2 (unpadded)");
    printf("Sample section : offset 0x%lX, %lu bytes (%lu frames)\n", (unsigned long)in->sample_offset,
           (unsigned long)in->sample_size, (unsigned long)in->frames);
    printf("Program maps   : %u\n", in->patch_maps);
    printf("Drum kits      : %u\n", in->drum_maps);
    printf("Instruments    : %u\n", in->instruments);
    printf("Patches        : %u\n", in->patches);
    printf("Sample headers : %u\n", in->samples);
    printf("Categories     : %u (%u alternatives)\n", in->categories, in->alternatives);
    if (in->info[0]) printf("\n%s\n", in->info);
    return 0;
}

static int cmd_programs(const ecw_bank *b)
{
    unsigned bank, prog, last = ECW_NONE;
    for (bank = 0; bank < 128; bank++) {
        unsigned m = ecw_patch_map_for_bank(b, bank);
        if (m == ECW_NONE || m == last) continue;
        last = m;
        printf("MIDI bank %u -> program map %u\n", bank, m);
        for (prog = 0; prog < 128; prog++) {
            unsigned i = ecw_program_instrument(b, m, prog);
            printf("  %3u %-26s ", prog, gm_names[prog]);
            if (i == ECW_NONE) printf("(none)\n");
            else print_instrument(b, i, "", 1);
        }
    }
    return 0;
}

static int cmd_drums(const ecw_bank *b)
{
    unsigned kit, note, last = ECW_NONE;
    for (kit = 0; kit < 128; kit++) {
        unsigned m = ecw_drum_map_for_kit(b, kit);
        if (m == ECW_NONE || m == last) continue;
        last = m;
        printf("Drum kit %u -> drum map %u\n", kit, m);
        for (note = 0; note < 128; note++) {
            unsigned i = ecw_drum_instrument(b, m, note);
            printf("  note %3u: ", note);
            if (i == ECW_NONE) printf("(none)\n");
            else print_instrument(b, i, "", 1);
        }
    }
    return 0;
}

static int cmd_instrument(const ecw_bank *b, unsigned index)
{
    ecw_instrument in;
    unsigned i, j;

    print_instrument(b, index, "", 0);
    if (ecw_get_instrument(b, index, &in) != ECW_OK) return 1;
    printf("\nraw:");
    for (j = 0; j < sizeof(in.raw); j++) printf(" %02X", in.raw[j]);
    printf("\n");
    for (i = 0; i < 2; i++) {
        ecw_patch p;
        static const char *env_names[3] = { "pitch", "wave ", "amp  " };
        if (in.type != ECW_INST_SAMPLE || !in.layer[i].used) continue;
        if (ecw_get_patch(b, in.layer[i].patch, &p) != ECW_OK) continue;
        printf("\npatch %u: pitch env depth %d, LFO pitch depth %d, key scale %u, checksum 0x%04X, "
               "split adjust %d, LFO %02X %02X %02X %02X\n", in.layer[i].patch, p.pitch_env_depth,
               p.lfo_pitch_depth, p.key_scale, p.checksum, p.split_adjust, p.lfo.depth, p.lfo.rate, p.lfo.fade_in,
               p.lfo.phase);
        for (j = 0; j < 3; j++) {
            const ecw_envelope *e = &p.env[j];
            static const char *modes[] = { "sustain", "auto release", "loop" };
            printf("  %s env: time/level %u/%u %u/%u %u/%u %u/%u, release %u; velocity: level %u, "
                   "attack %u, release %d; key %d; %s\n", env_names[j], e->time[0], e->level[0],
                   e->time[1], e->level[1], e->time[2], e->level[2], e->time[3], e->level[3],
                   e->time_release, e->velocity_to_level, e->velocity_to_attack,
                   e->velocity_to_release, e->key_to_time, e->mode <= 2 ? modes[e->mode] : "sustain");
        }
        printf("  raw:");
        for (j = 0; j < sizeof(p.raw); j++) printf("%s%02X", j % 16 ? " " : "\n    ", p.raw[j]);
        printf("\n");
    }
    return 0;
}

static int cmd_samples(const ecw_bank *b)
{
    const ecw_info *in = ecw_get_info(b);
    unsigned i;
    printf("  #   max  flags    tune     start  loop_start       end  frames\n");
    for (i = 0; i < in->samples; i++) {
        ecw_sample s;
        ecw_get_sample(b, i, &s);
        printf("%3u  %4u  0x%02X  %6d  %8lu  %10lu  %8lu  %6lu%s%s\n", i, s.max_note, s.flags, s.tune,
               (unsigned long)s.start, (unsigned long)s.loop_start, (unsigned long)s.end,
               (unsigned long)(s.end - s.start), s.looped ? "  loop" : "", s.transwave ? "  transwave" : "");
    }
    return 0;
}

static int cmd_note(const ecw_bank *b, unsigned bank, unsigned program, unsigned key, unsigned vel, int drum)
{
    ecw_voice_setup v[2];
    unsigned n = ecw_note_on(b, drum, bank, program, key, vel, v), i;

    printf("%s bank %u program %u key %u velocity %u: %u voice%s\n", drum ? "Drum" : "Melodic", bank,
           program, key, vel, n, n == 1 ? "" : "s");
    for (i = 0; i < n; i++) {
        double ratio = v[i].increment / 65536.0;
        printf("  voice %u: instrument %u layer %u, patch %u, sample %u (chosen by note %d)\n", i,
               v[i].instrument, v[i].slot + 1, v[i].patch, v[i].sample, v[i].sample_note);
        printf("    pitch %d (base %d), increment 0x%08lX = %.4f frames/frame, sample rate %.0f Hz\n",
               v[i].pitch, v[i].base_pitch, (unsigned long)v[i].increment, ratio, ratio * ECW_OUTPUT_RATE);
    }
    return 0;
}

static void put16(FILE *f, unsigned v) { fputc(v & 0xFF, f); fputc((v >> 8) & 0xFF, f); }
static void put32(FILE *f, unsigned long v) { put16(f, v & 0xFFFF); put16(f, (v >> 16) & 0xFFFF); }

static int write_wav(const char *path, const int16_t *frames, const ecw_sample *s, unsigned long rate)
{
    unsigned long n = s->end - s->start, i;
    unsigned long smpl = s->looped ? 36 + 24 : 0;
    FILE *f = fopen(path, "wb");
    if (f == NULL) return 0;

    fwrite("RIFF", 1, 4, f);
    put32(f, 4 + 24 + 8 + n * 2 + (smpl ? 8 + smpl : 0));
    fwrite("WAVEfmt ", 1, 8, f);
    put32(f, 16); put16(f, 1); put16(f, 1); put32(f, rate); put32(f, rate * 2); put16(f, 2); put16(f, 16);
    fwrite("data", 1, 4, f);
    put32(f, n * 2);
    for (i = 0; i < n; i++) put16(f, (unsigned)(uint16_t)frames[s->start + i]);
    if (smpl) {
        /* smpl chunk: one forward loop, positions relative to the sample start */
        fwrite("smpl", 1, 4, f);
        put32(f, smpl);
        put32(f, 0); put32(f, 0); put32(f, 1000000000UL / rate);
        put32(f, 60); put32(f, 0); put32(f, 0); put32(f, 0);
        put32(f, 1); put32(f, 0);
        put32(f, 0); put32(f, 0);
        put32(f, s->loop_start - s->start); put32(f, n - 1);
        put32(f, 0); put32(f, 0);
    }
    return fclose(f) == 0;
}

static int cmd_export(const ecw_bank *b, const char *dir, unsigned long rate)
{
    const ecw_info *in = ecw_get_info(b);
    unsigned i, written = 0;
    for (i = 0; i < in->samples; i++) {
        ecw_sample s;
        char path[1024];
        ecw_get_sample(b, i, &s);
        if (s.end <= s.start) continue;
        snprintf(path, sizeof(path), "%s/s%03u.wav", dir, i);
        if (!write_wav(path, ecw_frames(b), &s, rate)) {
            fprintf(stderr, "%s: cannot write (does the folder exist?)\n", path);
            return 1;
        }
        written++;
    }
    printf("Wrote %u samples to %s at %lu Hz.\n", written, dir, rate);
    return 0;
}

int main(int argc, char **argv)
{
    ecw_bank *b;
    char err[256];
    int rc;

    if (argc < 3) {
        usage();
        return 1;
    }
    if (ecw_open_file(argv[2], &b, err, sizeof(err)) != ECW_OK) {
        fprintf(stderr, "%s: %s\n", argv[2], err);
        return 1;
    }

    if (strcmp(argv[1], "info") == 0) rc = cmd_info(b);
    else if (strcmp(argv[1], "programs") == 0) rc = cmd_programs(b);
    else if (strcmp(argv[1], "drums") == 0) rc = cmd_drums(b);
    else if (strcmp(argv[1], "samples") == 0) rc = cmd_samples(b);
    else if (strcmp(argv[1], "instrument") == 0 && argc >= 4) rc = cmd_instrument(b, parse_uint(argv[3]));
    else if (strcmp(argv[1], "note") == 0 && argc >= 6)
        rc = cmd_note(b, parse_uint(argv[3]), parse_uint(argv[4]), parse_uint(argv[5]),
                      argc >= 7 ? parse_uint(argv[6]) : 100, argc >= 8 && strcmp(argv[7], "drum") == 0);
    else if (strcmp(argv[1], "export") == 0 && argc >= 4)
        rc = cmd_export(b, argv[3], argc >= 5 ? strtoul(argv[4], NULL, 10) : 22050UL);
    else {
        usage();
        rc = 1;
    }
    ecw_close(b);
    return rc;
}
