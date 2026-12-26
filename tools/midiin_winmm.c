/*
 * midiin_winmm - live MIDI input from a WinMM MIDI input port.
 *
 * The driver calls back on its own thread; bytes go through a
 * single-producer, single-consumer ring to the player thread. System
 * exclusive messages are not collected (the synth does not use them).
 */

#ifdef _MSC_VER
#define _CRT_SECURE_NO_WARNINGS
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <mmsystem.h>
#include <stdlib.h>
#include <string.h>

#include "midiin.h"

#define RING 8192    /* power of two */

struct midi_in {
    HMIDIIN        h;
    volatile LONG  head;     /* written by the callback */
    volatile LONG  tail;     /* written by the reader */
    unsigned char  ring[RING];
};

static void put(midi_in *m, unsigned char b)
{
    LONG head = m->head;
    if (((head + 1) & (RING - 1)) == m->tail) return;    /* full: drop */
    m->ring[head] = b;
    MemoryBarrier();
    m->head = (head + 1) & (RING - 1);
}

static void CALLBACK on_midi(HMIDIIN h, UINT msg, DWORD_PTR inst, DWORD_PTR p1, DWORD_PTR p2)
{
    midi_in *m = (midi_in *)inst;
    unsigned char st;
    (void)h;
    (void)p2;
    if (msg != MIM_DATA) return;
    st = (unsigned char)(p1 & 0xFF);
    if (st < 0x80 || st >= 0xF0) return;    /* channel messages only */
    put(m, st);
    put(m, (unsigned char)((p1 >> 8) & 0x7F));
    if ((st & 0xF0) != 0xC0 && (st & 0xF0) != 0xD0) put(m, (unsigned char)((p1 >> 16) & 0x7F));
}

midi_in *midi_in_open(const char *device, char *err, size_t errsz)
{
    midi_in *m;
    char *end;
    unsigned long id = strtoul(device, &end, 10);
    MMRESULT r;
    if (*end || end == device || id >= midiInGetNumDevs()) {
        _snprintf(err, errsz, "no MIDI input device %s (see -L)", device);
        err[errsz - 1] = 0;
        return NULL;
    }
    m = (midi_in *)calloc(1, sizeof(*m));
    if (!m) { _snprintf(err, errsz, "out of memory"); err[errsz - 1] = 0; return NULL; }
    r = midiInOpen(&m->h, (UINT)id, (DWORD_PTR)on_midi, (DWORD_PTR)m, CALLBACK_FUNCTION);
    if (r != MMSYSERR_NOERROR) {
        char msg[MAXERRORLENGTH];
        if (midiInGetErrorTextA(r, msg, sizeof(msg)) != MMSYSERR_NOERROR) strcpy(msg, "unknown error");
        _snprintf(err, errsz, "cannot open MIDI input %s: %s", device, msg);
        err[errsz - 1] = 0;
        free(m);
        return NULL;
    }
    midiInStart(m->h);
    return m;
}

size_t midi_in_read(midi_in *m, unsigned char *buf, size_t max)
{
    size_t n = 0;
    LONG tail = m->tail;
    while (n < max && tail != m->head) {
        MemoryBarrier();
        buf[n++] = m->ring[tail];
        tail = (tail + 1) & (RING - 1);
    }
    m->tail = tail;
    return n;
}

void midi_in_close(midi_in *m)
{
    if (!m) return;
    midiInStop(m->h);
    midiInReset(m->h);
    midiInClose(m->h);
    free(m);
}

void midi_in_list(FILE *f)
{
    UINT i, n = midiInGetNumDevs();
    fprintf(f, "MIDI input devices (-i N):\n");
    for (i = 0; i < n; i++) {
        MIDIINCAPSA caps;
        if (midiInGetDevCapsA(i, &caps, sizeof(caps)) == MMSYSERR_NOERROR)
            fprintf(f, "  %u  %s\n", i, caps.szPname);
    }
    if (!n) fprintf(f, "  (none)\n");
}
