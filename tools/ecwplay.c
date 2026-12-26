/*
 * ecwplay - play MIDI files, or live MIDI input, through an ECW bank in real
 * time, using the AudioPCI synth model in lib/ (22050 Hz, 16-bit stereo).
 *
 * Output goes to the sound device (WinMM on Windows, ALSA on Linux) or, with
 * -o -, as raw PCM to standard output for any other player.
 */

#ifdef _MSC_VER
#define _CRT_SECURE_NO_WARNINGS
#endif

#include "ecw.h"
#include "ecw_synth.h"
#include "smf.h"
#include "audio.h"
#include "midiin.h"
#include "version.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

#define CHUNK        ECW_SYNTH_BLOCK    /* frames rendered per step */
#define MAX_SECONDS  21600.0            /* a damaged file cannot play for days */

static volatile sig_atomic_t g_stop;

static void on_signal(int sig)
{
    (void)sig;
    g_stop = 1;
}

/* Turns a raw MIDI byte stream into synth messages: running status,
 * real-time bytes anywhere, system exclusive and system common skipped. */
typedef struct {
    unsigned char status, d[2];
    unsigned      need, have;
} midi_parser;

static void parse_bytes(midi_parser *p, const unsigned char *b, size_t n, ecw_synth *s)
{
    size_t i;
    for (i = 0; i < n; i++) {
        unsigned char c = b[i];
        if (c >= 0xF8) continue;
        if (c & 0x80) {
            p->status = c < 0xF0 ? c : 0;
            p->have = 0;
            p->need = ((c & 0xF0) == 0xC0 || (c & 0xF0) == 0xD0) ? 1 : 2;
            continue;
        }
        if (!p->status) continue;
        p->d[p->have++] = c;
        if (p->have == p->need) {
            ecw_synth_midi(s, p->status, p->d[0], p->need == 2 ? p->d[1] : 0);
            p->have = 0;
        }
    }
}

/* Where the sound goes: a device, or raw little-endian PCM on stdout. */
typedef struct {
    audio_out *dev;
    FILE      *raw;
} sink;

static int sink_write(sink *k, const int16_t *buf, size_t frames)
{
    if (k->dev) return audio_write(k->dev, buf, frames);
    {
        unsigned char tmp[CHUNK * 4];
        size_t i;
        for (i = 0; i < frames * 2; i++) {
            uint16_t v = (uint16_t)buf[i];
            tmp[i * 2] = (unsigned char)(v & 0xFF);
            tmp[i * 2 + 1] = (unsigned char)(v >> 8);
        }
        return fwrite(tmp, 4, frames, k->raw) == frames;
    }
}

typedef struct {
    ecw_synth   *synth;
    sink        *out;
    midi_in     *in;
    midi_parser  parser;
    int          quiet;
    unsigned long shown;     /* frame count at the last status line */
} player;

static void poll_input(player *p)
{
    unsigned char buf[512];
    size_t n;
    if (!p->in) return;
    while ((n = midi_in_read(p->in, buf, sizeof(buf))) > 0)
        parse_bytes(&p->parser, buf, n, p->synth);
}

static void show(player *p, const char *name, unsigned long frames, double length)
{
    unsigned long t = frames / ECW_SYNTH_RATE;
    if (p->quiet || frames - p->shown < ECW_SYNTH_RATE / 4) return;
    p->shown = frames;
    if (length >= 0) {
        unsigned long l = (unsigned long)(length + 0.999);    /* round up */
        fprintf(stderr, "\r%s  %lu:%02lu / %lu:%02lu  voices %3u ", name, t / 60, t % 60, l / 60, l % 60,
                ecw_synth_active_voices(p->synth));
    } else {
        fprintf(stderr, "\r%s  %lu:%02lu  voices %3u ", name, t / 60, t % 60, ecw_synth_active_voices(p->synth));
    }
    fflush(stderr);
}

/* Renders and outputs frames up to target (or forever if live and target is 0). */
static int run_to(player *p, unsigned long *frames, unsigned long target, const char *name, double length)
{
    int16_t buf[CHUNK * 2];
    while (!g_stop && *frames < target) {
        size_t k = target - *frames;
        if (k > CHUNK) k = CHUNK;
        poll_input(p);
        ecw_synth_render(p->synth, buf, k);
        if (!sink_write(p->out, buf, k)) {
            fprintf(stderr, "\necwplay: output error\n");
            return 0;
        }
        *frames += (unsigned long)k;
        show(p, name, *frames, length);
    }
    return 1;
}

/* Plays one file. Events are sent at their exact frame, as ecwrender does,
 * so the output is the same as ecwrender's for the same file. */
static int play_file(player *p, const char *path, double tail)
{
    smf_song song;
    char err[256];
    unsigned long frames = 0;
    double length;
    const char *name = strrchr(path, '/');
    size_t i;
#ifdef _WIN32
    const char *bs = strrchr(path, '\\');
    if (bs && (!name || bs > name)) name = bs;
#endif
    name = name ? name + 1 : path;

    if (!smf_load(path, &song, err, sizeof(err))) {
        fprintf(stderr, "ecwplay: %s\n", err);
        return 1;    /* skip to the next file */
    }
    length = song.n ? song.e[song.n - 1].time : 0.0;
    if (length > MAX_SECONDS) length = MAX_SECONDS;
    p->shown = (unsigned long)-1 / 2;
    for (i = 0; i < song.n && !g_stop; i++) {
        double t = song.e[i].time;
        if (t > MAX_SECONDS) break;
        if (!run_to(p, &frames, (unsigned long)(t * ECW_SYNTH_RATE + 0.5), name, length)) {
            smf_free(&song);
            return 0;
        }
        ecw_synth_midi(p->synth, song.e[i].status, song.e[i].d1, song.e[i].d2);
    }
    if (!run_to(p, &frames, frames + (unsigned long)(tail * ECW_SYNTH_RATE), name, length)) {
        smf_free(&song);
        return 0;
    }
    if (!p->quiet) fprintf(stderr, "\n");
    smf_free(&song);
    return 1;
}

static void usage(void)
{
    printf("ecwplay - Play MIDI Through an AudioPCI Bank in Real Time\nVersion " ECW_TOOLS_VERSION "\n" ECW_TOOLS_COPYRIGHT "\n\n"
           "Usage: ecwplay [options] BANK.ECW [FILE.MID ...]\n\n"
           "Plays the files in turn. With -i, also plays live MIDI input; with -i and\n"
           "no files, plays live input until Ctrl+C.\n\n"
           "  -r 0-3    synth reverb: off (default), or input level 1-3\n"
           "  -c 0-3    synth chorus: off (default); 1 = mixed half and half, 2 = added\n"
           "  -d DEV    audio output device (see -L)\n"
           "  -l MS     output latency in milliseconds (default 100)\n"
           "  -i DEV    live MIDI input device (see -L)\n"
           "  -o -      write raw PCM (22050 Hz, 16-bit little-endian stereo) to stdout\n"
           "  -t SEC    keep playing this long after each file ends (default 1)\n"
           "  -q        no status line\n"
           "  -L        list devices and exit\n\n"
           "Audio output: %s.\n", audio_backend());
}

int main(int argc, char **argv)
{
    const char *dev = NULL, *in_dev = NULL, *bank_path;
    int chorus = 0, reverb = 0, raw = 0, quiet = 0, a, ok = 1;
    unsigned latency = 100;
    double tail = 1.0;
    char err[256];
    ecw_bank *bank;
    sink out = { NULL, NULL };
    player p;

    for (a = 1; a < argc && argv[a][0] == '-' && argv[a][1] && !argv[a][2]; a++) {
        char o = argv[a][1];
        const char *v;
        if (o == 'q') { quiet = 1; continue; }
        if (o == 'L') {
            audio_list(stdout);
            midi_in_list(stdout);
            return 0;
        }
        if (o == 'h' || o == '?') { usage(); return 0; }
        if (a + 1 >= argc) {
            fprintf(stderr, "ecwplay: option -%c needs a value\n", o);
            return 2;
        }
        v = argv[++a];
        if (o == 'r' && strlen(v) == 1 && v[0] >= '0' && v[0] <= '3') reverb = v[0] - '0';
        else if (o == 'c' && strlen(v) == 1 && v[0] >= '0' && v[0] <= '3') chorus = v[0] - '0';
        else if (o == 'd') dev = v;
        else if (o == 'i') in_dev = v;
        else if (o == 'o' && strcmp(v, "-") == 0) raw = 1;
        else if (o == 'l' && atoi(v) >= 10 && atoi(v) <= 2000) latency = (unsigned)atoi(v);
        else if (o == 't' && atof(v) >= 0 && atof(v) <= 60) tail = atof(v);
        else {
            fprintf(stderr, "ecwplay: bad option -%c %s\n", o, v);
            return 2;
        }
    }
    if (a >= argc || (a + 1 >= argc && !in_dev)) {
        usage();
        return argc == 1 ? 0 : 2;
    }
    bank_path = argv[a++];

    if (ecw_open_file(bank_path, &bank, err, sizeof(err)) != ECW_OK) {
        fprintf(stderr, "ecwplay: %s\n", err);
        return 1;
    }
    memset(&p, 0, sizeof(p));
    p.synth = ecw_synth_new(bank);
    if (!p.synth) {
        fprintf(stderr, "ecwplay: out of memory\n");
        ecw_close(bank);
        return 1;
    }
    ecw_synth_set_effects(p.synth, chorus, reverb);
    p.quiet = quiet;
    p.out = &out;

    if (raw) {
#ifdef _WIN32
        _setmode(_fileno(stdout), _O_BINARY);
#endif
        out.raw = stdout;
    } else if (!(out.dev = audio_open(dev, ECW_SYNTH_RATE, latency, err, sizeof(err)))) {
        fprintf(stderr, "ecwplay: %s\n", err);
        ok = 0;
    }
    if (ok && in_dev && !(p.in = midi_in_open(in_dev, err, sizeof(err)))) {
        fprintf(stderr, "ecwplay: %s\n", err);
        ok = 0;
    }

    if (ok) {
        signal(SIGINT, on_signal);
#ifdef SIGTERM
        signal(SIGTERM, on_signal);
#endif
        if (a < argc) {
            for (; a < argc && ok && !g_stop; a++) {
                ok = play_file(&p, argv[a], tail);
                ecw_synth_reset(p.synth);
            }
        } else {
            unsigned long frames = 0;
            if (!quiet) fprintf(stderr, "Playing MIDI input %s; Ctrl+C to stop.\n", in_dev);
            p.shown = (unsigned long)-1 / 2;
            while (ok && !g_stop) {
                unsigned long target = frames + ECW_SYNTH_RATE;
                ok = run_to(&p, &frames, target, "live", -1.0);
                if (frames > 0x7FFFFFFFUL) frames = 0;    /* keep the clock from wrapping */
            }
        }
        if (g_stop && !quiet) fprintf(stderr, "\nStopped.\n");
        if (out.dev && ok && !g_stop) audio_drain(out.dev);
    }

    midi_in_close(p.in);
    audio_close(out.dev);
    if (out.raw) fflush(out.raw);
    ecw_synth_free(p.synth);
    ecw_close(bank);
    return ok ? 0 : 1;
}
