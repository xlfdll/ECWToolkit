/*
 * smf - Standard MIDI File loader shared by the tools.
 *
 * Loads format 0 and 1 files into one time-sorted list of channel messages,
 * with each event's time in seconds (the tempo map already applied).
 * System exclusive and meta events other than tempo are dropped.
 */

#ifndef ECW_SMF_H
#define ECW_SMF_H

#include <stddef.h>

typedef struct {
    double        time;        /* seconds from the start of the song */
    unsigned char status, d1, d2;
} smf_event;

typedef struct {
    smf_event *e;
    size_t     n;
} smf_song;

/* Returns 1 on success. On failure returns 0 and writes a message to err.
 * A malformed track is not fatal: the events before the damage are kept,
 * and a warning is printed to stderr. */
int smf_load(const char *path, smf_song *song, char *err, size_t errsz);

void smf_free(smf_song *song);

#endif /* ECW_SMF_H */
