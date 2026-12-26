/*
 * midiin_posix - live MIDI input from a raw MIDI device file or a FIFO,
 * read without blocking. Works wherever MIDI ports appear as character
 * devices: /dev/snd/midiC*D* (Linux ALSA), /dev/midi* (OSS), /dev/umidi*
 * (BSD).
 */

#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200112L
#endif

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "midiin.h"

struct midi_in {
    int fd;
};

midi_in *midi_in_open(const char *device, char *err, size_t errsz)
{
    midi_in *m = (midi_in *)malloc(sizeof(*m));
    if (!m) { snprintf(err, errsz, "out of memory"); return NULL; }
    m->fd = open(device, O_RDONLY | O_NONBLOCK | O_NOCTTY);
    if (m->fd < 0) {
        snprintf(err, errsz, "cannot open MIDI input %s: %s", device, strerror(errno));
        free(m);
        return NULL;
    }
    return m;
}

size_t midi_in_read(midi_in *m, unsigned char *buf, size_t max)
{
    ssize_t n = read(m->fd, buf, max);
    return n > 0 ? (size_t)n : 0;
}

void midi_in_close(midi_in *m)
{
    if (!m) return;
    close(m->fd);
    free(m);
}

void midi_in_list(FILE *f)
{
    fprintf(f, "MIDI input (-i PATH): a raw MIDI device such as /dev/snd/midiC1D0 (Linux),\n"
               "/dev/midi1 (OSS) or /dev/umidi0.0 (BSD), or a FIFO.\n");
}
