/*
 * audio_winmm - PCM output through the WinMM waveOut API. Available on every
 * Windows NT version (and Windows 9x), on all processors.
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

#include "audio.h"

#define NBUF 4

struct audio_out {
    HWAVEOUT  wo;
    HANDLE    done;              /* auto-reset event, signaled when a buffer finishes */
    WAVEHDR   hdr[NBUF];
    int16_t  *mem;
    size_t    frames_per_buf;    /* capacity of each buffer */
    size_t    fill;              /* frames already in the current buffer */
    int       cur;               /* buffer being filled */
};

static void wait_free(audio_out *a, int i)
{
    while (a->hdr[i].dwFlags & WHDR_INQUEUE)
        WaitForSingleObject(a->done, 100);
}

audio_out *audio_open(const char *device, unsigned rate, unsigned latency_ms, char *err, size_t errsz)
{
    audio_out *a;
    WAVEFORMATEX fmt;
    UINT id = WAVE_MAPPER;
    MMRESULT r;
    int i;

    if (device) {
        char *end;
        unsigned long n = strtoul(device, &end, 10);
        if (*end || end == device || n >= waveOutGetNumDevs()) {
            _snprintf(err, errsz, "no wave output device %s (see -L)", device);
            err[errsz - 1] = 0;
            return NULL;
        }
        id = (UINT)n;
    }
    a = (audio_out *)calloc(1, sizeof(*a));
    if (!a) { _snprintf(err, errsz, "out of memory"); err[errsz - 1] = 0; return NULL; }
    a->frames_per_buf = (size_t)rate * latency_ms / 1000 / NBUF;
    if (a->frames_per_buf < 64) a->frames_per_buf = 64;
    a->mem = (int16_t *)calloc(a->frames_per_buf * 2 * NBUF, sizeof(int16_t));
    a->done = CreateEvent(NULL, FALSE, FALSE, NULL);
    if (!a->mem || !a->done) {
        _snprintf(err, errsz, "out of memory");
        err[errsz - 1] = 0;
        audio_close(a);
        return NULL;
    }
    memset(&fmt, 0, sizeof(fmt));
    fmt.wFormatTag = WAVE_FORMAT_PCM;
    fmt.nChannels = 2;
    fmt.nSamplesPerSec = rate;
    fmt.wBitsPerSample = 16;
    fmt.nBlockAlign = 4;
    fmt.nAvgBytesPerSec = rate * 4;
    r = waveOutOpen(&a->wo, id, &fmt, (DWORD_PTR)a->done, 0, CALLBACK_EVENT);
    if (r != MMSYSERR_NOERROR) {
        char msg[MAXERRORLENGTH];
        if (waveOutGetErrorTextA(r, msg, sizeof(msg)) != MMSYSERR_NOERROR) strcpy(msg, "unknown error");
        _snprintf(err, errsz, "cannot open the wave output device: %s", msg);
        err[errsz - 1] = 0;
        a->wo = NULL;
        audio_close(a);
        return NULL;
    }
    for (i = 0; i < NBUF; i++) {
        a->hdr[i].lpData = (LPSTR)(a->mem + a->frames_per_buf * 2 * i);
        a->hdr[i].dwBufferLength = (DWORD)(a->frames_per_buf * 4);
        waveOutPrepareHeader(a->wo, &a->hdr[i], sizeof(WAVEHDR));
    }
    return a;
}

static int submit(audio_out *a)
{
    WAVEHDR *h = &a->hdr[a->cur];
    h->dwBufferLength = (DWORD)(a->fill * 4);
    if (waveOutWrite(a->wo, h, sizeof(WAVEHDR)) != MMSYSERR_NOERROR) return 0;
    a->cur = (a->cur + 1) % NBUF;
    a->fill = 0;
    return 1;
}

int audio_write(audio_out *a, const int16_t *frames, size_t count)
{
    while (count) {
        size_t k;
        if (a->fill == 0) wait_free(a, a->cur);
        k = a->frames_per_buf - a->fill;
        if (k > count) k = count;
        memcpy((int16_t *)a->hdr[a->cur].lpData + a->fill * 2, frames, k * 4);
        a->fill += k;
        frames += k * 2;
        count -= k;
        if (a->fill == a->frames_per_buf && !submit(a)) return 0;
    }
    return 1;
}

void audio_drain(audio_out *a)
{
    int i;
    if (a->fill) submit(a);
    for (i = 0; i < NBUF; i++) wait_free(a, i);
}

void audio_close(audio_out *a)
{
    int i;
    if (!a) return;
    if (a->wo) {
        waveOutReset(a->wo);
        for (i = 0; i < NBUF; i++)
            if (a->hdr[i].dwFlags & WHDR_PREPARED) waveOutUnprepareHeader(a->wo, &a->hdr[i], sizeof(WAVEHDR));
        waveOutClose(a->wo);
    }
    if (a->done) CloseHandle(a->done);
    free(a->mem);
    free(a);
}

const char *audio_backend(void) { return "WinMM waveOut"; }

void audio_list(FILE *f)
{
    UINT i, n = waveOutGetNumDevs();
    fprintf(f, "Wave output devices (-d N; default: the Windows default device):\n");
    for (i = 0; i < n; i++) {
        WAVEOUTCAPSA caps;
        if (waveOutGetDevCapsA(i, &caps, sizeof(caps)) == MMSYSERR_NOERROR)
            fprintf(f, "  %u  %s\n", i, caps.szPname);
    }
    if (!n) fprintf(f, "  (none)\n");
}
