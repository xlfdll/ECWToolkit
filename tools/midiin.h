/*
 * midiin - live MIDI input for the player, as a raw MIDI byte stream.
 *
 * midiin_winmm.c: a WinMM MIDI input port, by number (Windows).
 * midiin_posix.c: a raw MIDI device file or FIFO, by path, for example
 * /dev/snd/midiC1D0 (Linux) or /dev/umidi0.0 (BSD).
 */

#ifndef ECW_MIDIIN_H
#define ECW_MIDIIN_H

#include <stddef.h>
#include <stdio.h>

typedef struct midi_in midi_in;

/* Returns NULL and writes a message to err on failure. */
midi_in *midi_in_open(const char *device, char *err, size_t errsz);

/* Copies up to max received bytes into buf without waiting; returns the count. */
size_t midi_in_read(midi_in *m, unsigned char *buf, size_t max);

void midi_in_close(midi_in *m);

void midi_in_list(FILE *f);

#endif /* ECW_MIDIIN_H */
