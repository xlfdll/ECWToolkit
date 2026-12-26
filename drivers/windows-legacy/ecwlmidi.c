/*
 * ecwlmidi - the legacy build of the ECW MIDI driver, for older Windows NT:
 * 3.1, 3.5, 3.51, 4.0, 2000 and XP (x86). A user-mode WinMM MIDI output
 * driver. It installs as ecwmidi.dll, with the same device name and settings
 * as the current driver in drivers/windows, but its code is separate: it
 * plays through waveOut and is built without the C runtime (see minicrt.c),
 * using only functions Windows NT 3.1 already has.
 *
 * Programs see a MIDI output device named "ECW Synth (AudioPCI)". The
 * synth runs on its own thread and plays through waveOut. MIDI messages are
 * queued and applied before each 256-frame block (11.6 ms at 22,050 Hz), the
 * AudioPCI driver's own timing.
 *
 * Settings: Software\Xlfdll\ECWMidi under HKEY_CURRENT_USER;
 * for a value missing there, the same key under HKEY_LOCAL_MACHINE.
 *   Bank     REG_SZ / REG_EXPAND_SZ  path of the .ECW file
 *                                    (default %SystemRoot%\System32\drivers\EAPCI2M.ECW)
 *   Reverb   REG_DWORD 0-3           synth reverb (default 0)
 *   Chorus   REG_DWORD 0-3           synth chorus (default 0)
 *   Latency  REG_DWORD 40-1000       output buffering in milliseconds (default 150)
 * The environment variable ECWMIDI_BANK overrides Bank (for testing).
 * The settings are read again about once a second, so changes apply while
 * music plays.
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <stdlib.h>     /* malloc and friends: minicrt.c */
#include <string.h>

#include "ecw.h"
#include "ecw_synth.h"

/* From the DDK's mmddk.h, which the SDK does not include. */
#define MODM_GETNUMDEVS    1
#define MODM_GETDEVCAPS    2
#define MODM_OPEN          3
#define MODM_CLOSE         4
#define MODM_PREPARE       5
#define MODM_UNPREPARE     6
#define MODM_DATA          7
#define MODM_LONGDATA      8
#define MODM_RESET         9
#define MODM_GETVOLUME     10
#define MODM_SETVOLUME     11
#define DCB_WINDOW         1
#define DCB_TASK           2
#define DCB_FUNCTION       3
#define DCB_EVENT          5
#define DCB_TYPEMASK       7

typedef struct {
    HMIDI     hMidi;
    DWORD_PTR dwCallback;
    DWORD_PTR dwInstance;
} midiopendesc;

typedef BOOL (WINAPI *drivercallback_fn)(DWORD_PTR, DWORD, HDRVR, DWORD, DWORD_PTR, DWORD_PTR, DWORD_PTR);

#define DEVICE_NAME  L"ECW Synth (AudioPCI)"
#define SETTINGS     L"Software\\Xlfdll\\ECWMidi"
#define DEFAULT_BANK L"%SystemRoot%\\System32\\drivers\\EAPCI2M.ECW"
#define PATH_MAX_W   520
#define QSIZE        8192               /* queued MIDI messages, power of two */
#define MSG_RESET    0xFFFFFFFFu        /* not a MIDI message: reset the synth */
#define NBUF         4                  /* waveOut buffers */
#define POLL_BLOCKS  86                 /* settings checked every 86 blocks, about a second */

typedef struct client {
    DWORD_PTR      callback, instance;
    DWORD          flags;
    HMIDIOUT       handle;
    BYTE           running;             /* running status */
    struct client *next;
} client;

typedef struct {
    wchar_t  bank[PATH_MAX_W];
    int      reverb, chorus;
    unsigned latency;
} settings;

typedef struct {
    ecw_bank  *bank;
    ecw_synth *synth;
    HANDLE     thread, stop;
    settings   cur;
} engine;

static CRITICAL_SECTION g_lock;          /* clients, engine start and stop */
static CRITICAL_SECTION g_qlock;         /* the message queue */
static client     *g_clients;
static engine     *g_engine;
static DWORD       g_queue[QSIZE];
static unsigned    g_qhead, g_qtail;
static volatile DWORD g_volume = 0xFFFFFFFF;    /* low word left, high word right */
static drivercallback_fn g_drivercallback;

/* ---- callbacks to the program ------------------------------------------- */

/* DriverCallback if winmm has it; otherwise the same, done here. */
static void notify(const client *c, UINT msg, DWORD_PTR p1)
{
    DWORD type = HIWORD(c->flags) & DCB_TYPEMASK;
    if (g_drivercallback) {
        g_drivercallback(c->callback, HIWORD(c->flags), (HDRVR)c->handle, msg, c->instance, p1, 0);
        return;
    }
    if (!c->callback) return;
    switch (type) {
    case DCB_WINDOW: PostMessageW((HWND)c->callback, msg, (WPARAM)c->handle, (LPARAM)p1); break;
    case DCB_TASK:   PostThreadMessageW((DWORD)c->callback, msg, (WPARAM)c->handle, (LPARAM)p1); break;
    case DCB_FUNCTION:
        ((void (CALLBACK *)(HMIDIOUT, UINT, DWORD_PTR, DWORD_PTR, DWORD_PTR))c->callback)(c->handle, msg, c->instance, p1, 0);
        break;
    case DCB_EVENT:  SetEvent((HANDLE)c->callback); break;
    }
}

/* ---- the message queue -------------------------------------------------- */

static void queue_msg(DWORD m)
{
    EnterCriticalSection(&g_qlock);
    if (((g_qhead + 1) & (QSIZE - 1)) != g_qtail) {
        g_queue[g_qhead] = m;
        g_qhead = (g_qhead + 1) & (QSIZE - 1);
    }
    LeaveCriticalSection(&g_qlock);
}

static void drain_queue(ecw_synth *s)
{
    DWORD batch[256];
    unsigned n, i;
    do {
        n = 0;
        EnterCriticalSection(&g_qlock);
        while (n < 256 && g_qtail != g_qhead) {
            batch[n++] = g_queue[g_qtail];
            g_qtail = (g_qtail + 1) & (QSIZE - 1);
        }
        LeaveCriticalSection(&g_qlock);
        for (i = 0; i < n; i++) {
            DWORD m = batch[i];
            if (m == MSG_RESET) ecw_synth_reset(s);
            else ecw_synth_midi(s, m & 0xFF, (m >> 8) & 0x7F, (m >> 16) & 0x7F);
        }
    } while (n == 256);
}

static void all_notes_off(void)
{
    DWORD ch;
    for (ch = 0; ch < 16; ch++) {
        queue_msg(0xB0 | ch | (64u << 8));      /* sustain off */
        queue_msg(0xB0 | ch | (123u << 8));     /* all notes off */
    }
}

/* ---- MIDI parsing ------------------------------------------------------- */

static int is_reset_sysex(const BYTE *d, DWORD n)
{
    static const BYTE gs[] = { 0x42, 0x12, 0x40, 0x00, 0x7F, 0x00, 0x41, 0xF7 };
    static const BYTE xg[] = { 0x4C, 0x00, 0x00, 0x7E, 0x00, 0xF7 };
    if (n >= 6 && d[0] == 0xF0 && d[1] == 0x7E && d[3] == 0x09 && d[4] == 0x01 && d[5] == 0xF7) return 1;
    if (n >= 11 && d[0] == 0xF0 && d[1] == 0x41 && memcmp(d + 3, gs, 8) == 0) return 1;
    if (n >= 9 && d[0] == 0xF0 && d[1] == 0x43 && (d[2] & 0xF0) == 0x10 && memcmp(d + 3, xg, 6) == 0) return 1;
    return 0;
}

static int data_len(BYTE st)
{
    if (st < 0xF0) return (st & 0xE0) == 0xC0 ? 1 : 2;
    switch (st) {
    case 0xF1: case 0xF3: return 1;
    case 0xF2: return 2;
    case 0xF0: case 0xF7: return -1;
    default: return st >= 0xF8 ? -1 : 0;
    }
}

static void short_msg(client *c, DWORD m)
{
    BYTE st = (BYTE)(m & 0xFF);
    if (st >= 0xF8) return;
    if (!(st & 0x80)) {
        if (!c || !c->running) return;
        m = (m << 8) | c->running;
    } else if (st < 0xF0) {
        if (c) c->running = st;
    } else {
        if (c) c->running = 0;
        return;
    }
    queue_msg(m & 0xFFFFFF);
}

/* A long message: SysEx and ordinary MIDI bytes mixed, as the MCI sequencer sends. */
static void long_msg(client *c, const BYTE *d, DWORD n)
{
    DWORD i = 0;
    BYTE run = c ? c->running : 0;
    while (i < n) {
        BYTE b = d[i];
        int need;
        if (b >= 0xF8) { i++; continue; }
        if (b == 0xF0) {
            DWORD j = i + 1;
            while (j < n && d[j] != 0xF7) j++;
            if (j < n) j++;
            if (is_reset_sysex(d + i, j - i)) queue_msg(MSG_RESET);
            run = 0;
            i = j;
            continue;
        }
        if (b & 0x80) {
            i++;
            if (b >= 0xF0) {
                need = data_len(b);
                run = 0;
                i += need > 0 ? (DWORD)need : 0;
                continue;
            }
            run = b;
        } else if (!run) {
            i++;
            continue;
        }
        need = data_len(run);
        if (i + (DWORD)need > n) break;
        if (need == 1) queue_msg(run | ((DWORD)d[i] << 8));
        else queue_msg(run | ((DWORD)d[i] << 8) | ((DWORD)d[i + 1] << 16));
        i += (DWORD)need;
    }
    if (c) c->running = run;
}

/* ---- settings ------------------------------------------------------------ */

static DWORD reg_dword(HKEY keys[2], const wchar_t *name, DWORD def, DWORD lo, DWORD hi)
{
    int i;
    for (i = 0; i < 2; i++) {
        DWORD v, type, size = sizeof(v);
        if (keys[i] && RegQueryValueExW(keys[i], name, NULL, &type, (BYTE *)&v, &size) == ERROR_SUCCESS &&
            type == REG_DWORD && v >= lo && v <= hi)
            return v;
    }
    return def;
}

static void read_settings(settings *st)
{
    HKEY keys[2] = { NULL, NULL };
    wchar_t raw[PATH_MAX_W];
    int i;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, SETTINGS, 0, KEY_READ, &keys[0]) != ERROR_SUCCESS) keys[0] = NULL;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, SETTINGS, 0, KEY_READ, &keys[1]) != ERROR_SUCCESS) keys[1] = NULL;

    raw[0] = 0;
    if (GetEnvironmentVariableW(L"ECWMIDI_BANK", raw, PATH_MAX_W) == 0 || !raw[0]) {
        raw[0] = 0;
        for (i = 0; i < 2 && !raw[0]; i++) {
            DWORD type, size = sizeof(raw) - sizeof(wchar_t);
            if (keys[i] && RegQueryValueExW(keys[i], L"Bank", NULL, &type, (BYTE *)raw, &size) == ERROR_SUCCESS &&
                (type == REG_SZ || type == REG_EXPAND_SZ))
                raw[size / sizeof(wchar_t)] = 0;
            else
                raw[0] = 0;
        }
    }
    if (!raw[0]) lstrcpyW(raw, DEFAULT_BANK);
    if (!ExpandEnvironmentStringsW(raw, st->bank, PATH_MAX_W) || !st->bank[0]) lstrcpyW(st->bank, raw);
    st->bank[PATH_MAX_W - 1] = 0;
    st->reverb = (int)reg_dword(keys, L"Reverb", 0, 0, 3);
    st->chorus = (int)reg_dword(keys, L"Chorus", 0, 0, 3);
    st->latency = reg_dword(keys, L"Latency", 150, 40, 1000);
    if (keys[0]) RegCloseKey(keys[0]);
    if (keys[1]) RegCloseKey(keys[1]);
}

static ecw_bank *load_bank(const wchar_t *path)
{
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD size, got;
    ecw_bank *bank = NULL;
    void *data;
    if (f == INVALID_HANDLE_VALUE) return NULL;
    size = GetFileSize(f, NULL);
    if (size != 0xFFFFFFFF && size > 0 && size < 0x10000000 && (data = malloc(size)) != NULL) {
        if (ReadFile(f, data, size, &got, NULL) && got == size) ecw_open_memory(data, got, &bank, NULL, 0);
        free(data);    /* the library keeps its own copy */
    }
    CloseHandle(f);
    return bank;
}

/* Applies changed settings: effects at once, a new bank by replacing the synth
 * (notes playing stop). Returns 1 if the latency changed (reopen the output). */
static int apply_settings(engine *e)
{
    settings st;
    int reopen = 0;
    read_settings(&st);
    if (lstrcmpiW(st.bank, e->cur.bank) != 0) {
        ecw_bank *bank = load_bank(st.bank);
        ecw_synth *synth = bank ? ecw_synth_new(bank) : NULL;
        if (synth) {
            ecw_synth_free(e->synth);
            ecw_close(e->bank);
            e->synth = synth;
            e->bank = bank;
            lstrcpyW(e->cur.bank, st.bank);
            e->cur.reverb = e->cur.chorus = -1;
        } else {
            ecw_close(bank);
        }
    }
    if (st.reverb != e->cur.reverb || st.chorus != e->cur.chorus) {
        e->cur.reverb = st.reverb;
        e->cur.chorus = st.chorus;
        ecw_synth_set_effects(e->synth, e->cur.chorus, e->cur.reverb);
    }
    if (st.latency != e->cur.latency) {
        e->cur.latency = st.latency;
        reopen = 1;
    }
    return reopen;
}

/* ---- sound output through waveOut --------------------------------------- */

typedef struct {
    HWAVEOUT h;
    WAVEHDR  hdr[NBUF];
    int      queued[NBUF];
    int16_t *mem;
    DWORD    frames;          /* per buffer, a multiple of the synth block */
    DWORD    fill;            /* frames written into the current buffer */
    int      cur;
    HANDLE   done;
} wave_out;

static void CALLBACK wave_cb(HWAVEOUT h, UINT msg, DWORD_PTR inst, DWORD_PTR p1, DWORD_PTR p2)
{
    (void)h; (void)p1; (void)p2;
    if (msg == WOM_DONE) SetEvent((HANDLE)inst);    /* allowed in a wave callback */
}

static wave_out *wave_open(unsigned latency_ms)
{
    WAVEFORMATEX wf;
    wave_out *w = (wave_out *)calloc(1, sizeof(*w));
    UINT dev, n;
    MMRESULT r = MMSYSERR_ERROR;
    int i;
    if (!w) return NULL;
    w->frames = (DWORD)((latency_ms * ECW_SYNTH_RATE / 1000 / NBUF + ECW_SYNTH_BLOCK - 1) / ECW_SYNTH_BLOCK) * ECW_SYNTH_BLOCK;
    if (w->frames < ECW_SYNTH_BLOCK) w->frames = ECW_SYNTH_BLOCK;
    w->mem = (int16_t *)calloc(NBUF * w->frames * 2, sizeof(int16_t));
    w->done = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!w->mem || !w->done) goto fail;

    memset(&wf, 0, sizeof(wf));
    wf.wFormatTag = WAVE_FORMAT_PCM;
    wf.nChannels = 2;
    wf.nSamplesPerSec = ECW_SYNTH_RATE;
    wf.wBitsPerSample = 16;
    wf.nBlockAlign = 4;
    wf.nAvgBytesPerSec = ECW_SYNTH_RATE * 4;
    /* The wave mapper first; Windows NT 3.1 may not have one, so then each device. */
    r = waveOutOpen(&w->h, WAVE_MAPPER, &wf, (DWORD_PTR)wave_cb, (DWORD_PTR)w->done, CALLBACK_FUNCTION);
    for (dev = 0, n = waveOutGetNumDevs(); r != MMSYSERR_NOERROR && dev < n; dev++)
        r = waveOutOpen(&w->h, dev, &wf, (DWORD_PTR)wave_cb, (DWORD_PTR)w->done, CALLBACK_FUNCTION);
    if (r != MMSYSERR_NOERROR) goto fail;
    for (i = 0; i < NBUF; i++) {
        w->hdr[i].lpData = (LPSTR)(w->mem + i * w->frames * 2);
        w->hdr[i].dwBufferLength = w->frames * 4;
        if (waveOutPrepareHeader(w->h, &w->hdr[i], sizeof(WAVEHDR)) != MMSYSERR_NOERROR) goto fail_open;
    }
    return w;

fail_open:
    for (i = 0; i < NBUF; i++)
        if (w->hdr[i].dwFlags & WHDR_PREPARED) waveOutUnprepareHeader(w->h, &w->hdr[i], sizeof(WAVEHDR));
    waveOutClose(w->h);
fail:
    if (w->done) CloseHandle(w->done);
    free(w->mem);
    free(w);
    return NULL;
}

/* Adds one block. Returns 1 if written, 0 if stopped, -1 on a device error. */
static int wave_write(wave_out *w, const int16_t *block, HANDLE stop)
{
    WAVEHDR *h = &w->hdr[w->cur];
    if (w->fill == 0) {
        /* Wait until this buffer has played. */
        while (w->queued[w->cur] && !(h->dwFlags & WHDR_DONE)) {
            HANDLE ev[2];
            ev[0] = stop;
            ev[1] = w->done;
            if (WaitForMultipleObjects(2, ev, FALSE, 1000) == WAIT_OBJECT_0) return 0;
        }
        w->queued[w->cur] = 0;
    }
    memcpy((int16_t *)h->lpData + w->fill * 2, block, ECW_SYNTH_BLOCK * 4);
    w->fill += ECW_SYNTH_BLOCK;
    if (w->fill >= w->frames) {
        h->dwFlags &= ~WHDR_DONE;
        if (waveOutWrite(w->h, h, sizeof(WAVEHDR)) != MMSYSERR_NOERROR) return -1;
        w->queued[w->cur] = 1;
        w->fill = 0;
        w->cur = (w->cur + 1) % NBUF;
    }
    return 1;
}

static void wave_close(wave_out *w)
{
    int i;
    if (!w) return;
    waveOutReset(w->h);
    for (i = 0; i < NBUF; i++) waveOutUnprepareHeader(w->h, &w->hdr[i], sizeof(WAVEHDR));
    waveOutClose(w->h);
    CloseHandle(w->done);
    free(w->mem);
    free(w);
}

static void apply_volume(int16_t *buf, DWORD frames)
{
    DWORD v = g_volume, i;
    long l = (long)(v & 0xFFFF), r = (long)(v >> 16);
    if (l == 0xFFFF && r == 0xFFFF) return;
    for (i = 0; i < frames; i++) {
        buf[i * 2] = (int16_t)(buf[i * 2] * l / 0xFFFF);
        buf[i * 2 + 1] = (int16_t)(buf[i * 2 + 1] * r / 0xFFFF);
    }
}

/* ---- the engine ---------------------------------------------------------- */

static DWORD WINAPI audio_thread(LPVOID arg)
{
    engine *e = (engine *)arg;
    int16_t buf[ECW_SYNTH_BLOCK * 2];
    unsigned countdown = POLL_BLOCKS;

    while (WaitForSingleObject(e->stop, 0) != WAIT_OBJECT_0) {
        wave_out *w = wave_open(e->cur.latency);
        if (!w) {
            /* No device: keep consuming messages, try again later. */
            if (WaitForSingleObject(e->stop, 1000) == WAIT_OBJECT_0) break;
            drain_queue(e->synth);
            apply_settings(e);
            continue;
        }
        for (;;) {
            int r;
            if (--countdown == 0) {
                countdown = POLL_BLOCKS;
                if (apply_settings(e)) break;    /* new latency: reopen */
            }
            drain_queue(e->synth);
            ecw_synth_render(e->synth, buf, ECW_SYNTH_BLOCK);
            apply_volume(buf, ECW_SYNTH_BLOCK);
            r = wave_write(w, buf, e->stop);
            if (r != 1) break;
        }
        wave_close(w);
    }
    return 0;
}

static void engine_free(engine *e)
{
    if (e->stop) CloseHandle(e->stop);
    ecw_synth_free(e->synth);
    ecw_close(e->bank);
    free(e);
}

static MMRESULT engine_start(void)
{
    engine *e = (engine *)calloc(1, sizeof(*e));
    DWORD tid;
    if (!e) return MMSYSERR_NOMEM;
    read_settings(&e->cur);
    e->bank = load_bank(e->cur.bank);
    if (!e->bank) {
        engine_free(e);
        return MMSYSERR_ERROR;    /* bank missing or not an ECW file */
    }
    e->synth = ecw_synth_new(e->bank);
    e->stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!e->synth || !e->stop) {
        engine_free(e);
        return MMSYSERR_NOMEM;
    }
    ecw_synth_set_effects(e->synth, e->cur.chorus, e->cur.reverb);
    EnterCriticalSection(&g_qlock);
    g_qhead = g_qtail = 0;
    LeaveCriticalSection(&g_qlock);
    e->thread = CreateThread(NULL, 0, audio_thread, e, 0, &tid);    /* NT 3.x needs the id pointer */
    if (!e->thread) {
        engine_free(e);
        return MMSYSERR_NOMEM;
    }
    SetThreadPriority(e->thread, THREAD_PRIORITY_TIME_CRITICAL);
    g_engine = e;
    return MMSYSERR_NOERROR;
}

static void engine_stop(void)
{
    engine *e = g_engine;
    if (!e) return;
    g_engine = NULL;
    SetEvent(e->stop);
    if (WaitForSingleObject(e->thread, 5000) != WAIT_OBJECT_0) {
        CloseHandle(e->thread);    /* stuck in the sound system: leave it allocated */
        return;
    }
    CloseHandle(e->thread);
    engine_free(e);
}

/* ---- the driver interface ----------------------------------------------- */

static DWORD get_caps(void *out, DWORD size)
{
    MIDIOUTCAPSW caps;
    if (!out) return MMSYSERR_INVALPARAM;
    memset(&caps, 0, sizeof(caps));
    caps.wMid = 0xFFFF;                 /* MM_UNMAPPED */
    caps.wPid = 0xFFFF;
    caps.vDriverVersion = 0x0100;
    lstrcpyW(caps.szPname, DEVICE_NAME);
    caps.wTechnology = MOD_SWSYNTH;
    caps.wVoices = ECW_SYNTH_VOICES;
    caps.wNotes = ECW_SYNTH_VOICES;
    caps.wChannelMask = 0xFFFF;
    caps.dwSupport = MIDICAPS_VOLUME | MIDICAPS_LRVOLUME;
    memcpy(out, &caps, size < sizeof(caps) ? size : sizeof(caps));
    return MMSYSERR_NOERROR;
}

DWORD APIENTRY modMessage(UINT id, UINT msg, DWORD_PTR user, DWORD_PTR p1, DWORD_PTR p2)
{
    client *c = (client *)user;
    if (id != 0 && msg != MODM_GETNUMDEVS) return MMSYSERR_BADDEVICEID;

    switch (msg) {
    case MODM_GETNUMDEVS:
        return 1;
    case MODM_GETDEVCAPS:
        return get_caps((void *)p1, (DWORD)p2);
    case MODM_OPEN: {
        const midiopendesc *d = (const midiopendesc *)p1;
        MMRESULT r = MMSYSERR_NOERROR;
        if (!d || !user) return MMSYSERR_INVALPARAM;
        c = (client *)calloc(1, sizeof(*c));
        if (!c) return MMSYSERR_NOMEM;
        c->callback = d->dwCallback;
        c->instance = d->dwInstance;
        c->flags = (DWORD)p2;
        c->handle = (HMIDIOUT)d->hMidi;
        EnterCriticalSection(&g_lock);
        if (!g_clients) r = engine_start();
        if (r == MMSYSERR_NOERROR) {
            c->next = g_clients;
            g_clients = c;
        }
        LeaveCriticalSection(&g_lock);
        if (r != MMSYSERR_NOERROR) {
            free(c);
            return r;
        }
        *(DWORD_PTR *)user = (DWORD_PTR)c;
        notify(c, MOM_OPEN, 0);
        return MMSYSERR_NOERROR;
    }
    case MODM_CLOSE: {
        client **pp;
        if (!c) return MMSYSERR_INVALHANDLE;
        all_notes_off();
        EnterCriticalSection(&g_lock);
        for (pp = &g_clients; *pp && *pp != c; pp = &(*pp)->next) {}
        if (*pp) *pp = c->next;
        if (!g_clients) engine_stop();
        LeaveCriticalSection(&g_lock);
        notify(c, MOM_CLOSE, 0);
        free(c);
        return MMSYSERR_NOERROR;
    }
    case MODM_DATA:
        short_msg(c, (DWORD)p1);
        return MMSYSERR_NOERROR;
    case MODM_LONGDATA: {
        MIDIHDR *h = (MIDIHDR *)p1;
        if (!c) return MMSYSERR_INVALHANDLE;
        if (!h) return MMSYSERR_INVALPARAM;
        if (!(h->dwFlags & MHDR_PREPARED)) return MIDIERR_UNPREPARED;
        if (h->lpData) long_msg(c, (const BYTE *)h->lpData, h->dwBufferLength);
        h->dwFlags = (h->dwFlags & ~MHDR_INQUEUE) | MHDR_DONE;
        notify(c, MOM_DONE, (DWORD_PTR)h);
        return MMSYSERR_NOERROR;
    }
    case MODM_RESET:
        all_notes_off();
        return MMSYSERR_NOERROR;
    case MODM_GETVOLUME:
        if (!p1) return MMSYSERR_INVALPARAM;
        *(DWORD *)p1 = g_volume;
        return MMSYSERR_NOERROR;
    case MODM_SETVOLUME:
        g_volume = (DWORD)p1;
        return MMSYSERR_NOERROR;
    default:
        return MMSYSERR_NOTSUPPORTED;    /* WinMM prepares headers itself */
    }
}

LRESULT CALLBACK DriverProc(DWORD_PTR id, HDRVR drv, UINT msg, LPARAM p1, LPARAM p2)
{
    (void)id; (void)drv; (void)p1; (void)p2;
    switch (msg) {
    case DRV_LOAD:
    case DRV_ENABLE:
    case DRV_OPEN:
    case DRV_CLOSE:
    case DRV_DISABLE:
    case DRV_FREE:
        return 1;
    case DRV_QUERYCONFIGURE:
        return 0;
    case DRV_INSTALL:
    case DRV_REMOVE:
        return DRVCNF_OK;
    default:
        return 0;
    }
}

/* The DLL's entry point (there is no C runtime to call it). */
BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved)
{
    (void)inst; (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        HMODULE mm = GetModuleHandleW(L"winmm.dll");
        InitializeCriticalSection(&g_lock);
        InitializeCriticalSection(&g_qlock);
        if (mm) g_drivercallback = (drivercallback_fn)(void *)GetProcAddress(mm, "DriverCallback");
    } else if (reason == DLL_PROCESS_DETACH) {
        DeleteCriticalSection(&g_qlock);
        DeleteCriticalSection(&g_lock);
    }
    return TRUE;
}
