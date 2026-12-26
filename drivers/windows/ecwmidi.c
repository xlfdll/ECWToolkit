/*
 * ecwmidi - a Windows MIDI output driver (user-mode WinMM driver) that plays
 * through the AudioPCI synth model in lib/ with an ECW bank.
 *
 * Programs see it as a MIDI output device, "ECW Synth (AudioPCI)". The synth
 * runs on its own audio thread, which streams to the default sound device
 * through WASAPI (Vista and later) or waveOut (older systems). MIDI messages
 * from programs are queued and applied before each 256-frame block, the same
 * timing as the AudioPCI driver.
 *
 * Settings: Software\Xlfdll\ECWMidi under HKEY_CURRENT_USER; for a
 * value missing there, the same key under HKEY_LOCAL_MACHINE (all users)
 *   Bank     REG_SZ / REG_EXPAND_SZ  path of the .ECW file
 *                                    (default %SystemRoot%\System32\drivers\EAPCI2M.ECW)
 *   Reverb   REG_DWORD 0-3           synth reverb (default 0)
 *   Chorus   REG_DWORD 0-3           synth chorus (default 0)
 *   Latency  REG_DWORD 20-500        output buffering in milliseconds (default 80)
 * The environment variable ECWMIDI_BANK overrides Bank (for testing).
 * Settings are read when the first program opens the device.
 */

#ifdef _MSC_VER
#define _CRT_SECURE_NO_WARNINGS
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <mmsystem.h>
#include <objbase.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ecw.h"
#include "ecw_synth.h"
#include "audio.h"
#include "wasapi_out.h"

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

typedef struct {
    HMIDI     hMidi;
    DWORD_PTR dwCallback;
    DWORD_PTR dwInstance;
} ecw_midiopendesc;

BOOL WINAPI DriverCallback(DWORD_PTR dwCallback, DWORD dwFlags, HDRVR hDevice, DWORD dwMsg, DWORD_PTR dwUser,
                           DWORD_PTR dwParam1, DWORD_PTR dwParam2);

#define DEVICE_NAME  L"ECW Synth (AudioPCI)"
#define SETTINGS     L"Software\\Xlfdll\\ECWMidi"
#define QSIZE        8192               /* queued MIDI messages, power of two */
#define MSG_RESET    0xFFFFFFFFu        /* not a MIDI message: reset the synth */

/* One open handle from a program. */
typedef struct client {
    DWORD_PTR      callback, instance;
    DWORD          flags;
    HMIDIOUT       handle;
    BYTE           running;     /* running status for messages sent without a status byte */
    struct client *next;
} client;

/* The synth and its audio thread, shared by all clients of this process. */
typedef struct {
    ecw_bank  *bank;
    ecw_synth *synth;
    HANDLE     thread, stop;
    unsigned   latency;
    int        reverb, chorus;
    wchar_t    bank_path[MAX_PATH * 2];    /* the bank in use, to notice a new setting */
} engine;

/* The settings, read the same way at open and when they change. */
typedef struct {
    wchar_t  bank[MAX_PATH * 2];
    int      reverb, chorus;
    unsigned latency;
} settings;

static void read_settings(settings *st);
static ecw_bank *load_bank(const wchar_t *path);

static CRITICAL_SECTION g_lock;          /* clients, engine start and stop */
static CRITICAL_SECTION g_qlock;         /* the message queue */
static client     *g_clients;
static engine     *g_engine;
static DWORD       g_queue[QSIZE];
static unsigned    g_qhead, g_qtail;
static volatile LONG g_volume = (LONG)0xFFFFFFFF;    /* low word left, high word right */

static void notify(const client *c, UINT msg, DWORD_PTR p1)
{
    DriverCallback(c->callback, HIWORD(c->flags), (HDRVR)c->handle, msg, c->instance, p1, 0);
}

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

static void apply_volume(int16_t *buf, size_t frames)
{
    DWORD v = (DWORD)g_volume;
    long l = (long)(v & 0xFFFF), r = (long)(v >> 16);
    size_t i;
    if (l == 0xFFFF && r == 0xFFFF) return;
    for (i = 0; i < frames; i++) {
        buf[i * 2] = (int16_t)(buf[i * 2] * l / 0xFFFF);
        buf[i * 2 + 1] = (int16_t)(buf[i * 2 + 1] * r / 0xFFFF);
    }
}

/* Applies changed settings. Effects change at once; a new bank replaces the
 * synth (notes playing stop); a new latency reopens the output (returns 1). */
static int apply_settings(engine *e)
{
    settings st;
    int reopen = 0;
    read_settings(&st);
    if (_wcsicmp(st.bank, e->bank_path) != 0) {
        ecw_bank *bank = load_bank(st.bank);
        ecw_synth *synth = bank ? ecw_synth_new(bank) : NULL;
        if (synth) {
            ecw_synth_free(e->synth);
            ecw_close(e->bank);
            e->synth = synth;
            e->bank = bank;
            wcscpy(e->bank_path, st.bank);
            e->reverb = e->chorus = -1;    /* set them on the new synth below */
        } else {
            ecw_close(bank);               /* not loadable: keep playing the old bank */
        }
    }
    if (st.reverb != e->reverb || st.chorus != e->chorus) {
        e->reverb = st.reverb;
        e->chorus = st.chorus;
        ecw_synth_set_effects(e->synth, e->chorus, e->reverb);
    }
    if (st.latency != e->latency) {
        e->latency = st.latency;
        reopen = 1;
    }
    return reopen;
}

/* Watches this user's and all users' settings keys. Windows can only watch a
 * key that exists, so this user's key is created; a key that cannot be opened
 * (all users' before a bank is copied) is tried again about once a second. */
typedef struct {
    HKEY   key[2];
    HANDLE event[2];
} watcher;

static int watch_arm(watcher *w)
{
    int i, opened = 0;
    for (i = 0; i < 2; i++) {
        LONG r;
        if (!w->event[i] || w->key[i]) continue;    /* already watched: one notification at a time */
        r = i == 0
            ? RegCreateKeyExW(HKEY_CURRENT_USER, SETTINGS, 0, NULL, 0, KEY_NOTIFY | KEY_READ, NULL, &w->key[i], NULL)
            : RegOpenKeyExW(HKEY_LOCAL_MACHINE, SETTINGS, 0, KEY_NOTIFY | KEY_READ | KEY_WOW64_64KEY, &w->key[i]);
        if (r != ERROR_SUCCESS) { w->key[i] = NULL; continue; }
        opened = 1;
        if (RegNotifyChangeKeyValue(w->key[i], FALSE, REG_NOTIFY_CHANGE_LAST_SET, w->event[i], TRUE) != ERROR_SUCCESS) {
            RegCloseKey(w->key[i]);
            w->key[i] = NULL;
        }
    }
    return opened;
}

/* Returns 1 if the settings may have changed. */
static int watch_poll(watcher *w, unsigned *countdown)
{
    int changed = 0, i;
    for (i = 0; i < 2; i++) {
        if (w->event[i] && w->key[i] && WaitForSingleObject(w->event[i], 0) == WAIT_OBJECT_0) {
            /* Reopen it: the change may have been the key's deletion. */
            RegCloseKey(w->key[i]);
            w->key[i] = NULL;
            changed = 1;
        }
    }
    if (changed || --*countdown == 0) {
        *countdown = ECW_SYNTH_RATE / ECW_SYNTH_BLOCK;    /* about a second */
        if (watch_arm(w) && !changed) changed = 2;        /* a key appeared: its values may be new */
    }
    return changed;
}

static void watch_close(watcher *w)
{
    int i;
    for (i = 0; i < 2; i++) {
        if (w->key[i]) RegCloseKey(w->key[i]);
        if (w->event[i]) CloseHandle(w->event[i]);
    }
}

static DWORD WINAPI audio_thread(LPVOID arg)
{
    engine *e = (engine *)arg;
    int16_t buf[ECW_SYNTH_BLOCK * 2];
    HRESULT com = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    watcher w;
    unsigned countdown = 1;

    /* The notifications belong to this thread, which lasts as long as the engine. */
    memset(&w, 0, sizeof(w));
    w.event[0] = CreateEvent(NULL, FALSE, FALSE, NULL);
    w.event[1] = CreateEvent(NULL, FALSE, FALSE, NULL);
    watch_arm(&w);

    while (WaitForSingleObject(e->stop, 0) != WAIT_OBJECT_0) {
        wasapi_out *wo_wasapi = wasapi_open(ECW_SYNTH_RATE, e->latency);
        audio_out *wo = NULL;
        char err[256];
        if (!wo_wasapi && !(wo = audio_open(NULL, ECW_SYNTH_RATE, e->latency, err, sizeof(err)))) {
            /* No device: keep consuming messages, retry later. */
            if (WaitForSingleObject(e->stop, 1000) == WAIT_OBJECT_0) break;
            drain_queue(e->synth);
            if (watch_poll(&w, &countdown)) apply_settings(e);
            continue;
        }
        for (;;) {
            int r;
            if (watch_poll(&w, &countdown) && apply_settings(e)) break;    /* new latency: reopen */
            drain_queue(e->synth);
            ecw_synth_render(e->synth, buf, ECW_SYNTH_BLOCK);
            apply_volume(buf, ECW_SYNTH_BLOCK);
            if (wo_wasapi) {
                r = wasapi_write(wo_wasapi, buf, ECW_SYNTH_BLOCK, e->stop);
            } else {
                r = audio_write(wo, buf, ECW_SYNTH_BLOCK) ? 1 : -1;
                if (r == 1 && WaitForSingleObject(e->stop, 0) == WAIT_OBJECT_0) r = 0;
            }
            if (r != 1) break;    /* stop (0) or device error (-1): reopen */
        }
        wasapi_close(wo_wasapi);
        audio_close(wo);
    }
    watch_close(&w);
    if (SUCCEEDED(com)) CoUninitialize();
    return 0;
}

/* keys[0] = this user's settings, keys[1] = all users'; either may be NULL. */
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

/* Reads the bank path from the environment, the registry, or the default. */
static void bank_path(HKEY keys[2], wchar_t *out, DWORD cch)
{
    wchar_t raw[MAX_PATH * 2];
    int i;
    raw[0] = 0;
    if (GetEnvironmentVariableW(L"ECWMIDI_BANK", raw, MAX_PATH * 2) == 0 || !raw[0]) {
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
    if (!raw[0]) wcscpy(raw, L"%SystemRoot%\\System32\\drivers\\EAPCI2M.ECW");
    if (!ExpandEnvironmentStringsW(raw, out, cch) || !out[0]) wcsncpy(out, raw, cch - 1);
    out[cch - 1] = 0;
}

static ecw_bank *load_bank_file(const wchar_t *path)
{
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    LARGE_INTEGER size;
    ecw_bank *bank = NULL;
    void *data;
    DWORD got;
    if (f == INVALID_HANDLE_VALUE) return NULL;
    if (GetFileSizeEx(f, &size) && size.QuadPart > 0 && size.QuadPart < 0x10000000 &&
        (data = malloc((size_t)size.QuadPart)) != NULL) {
        if (ReadFile(f, data, (DWORD)size.QuadPart, &got, NULL) && got == (DWORD)size.QuadPart)
            ecw_open_memory(data, got, &bank, NULL, 0);
        free(data);    /* the library keeps its own copy */
    }
    CloseHandle(f);
    return bank;
}

static void engine_free(engine *e)
{
    if (e->stop) CloseHandle(e->stop);
    ecw_synth_free(e->synth);
    ecw_close(e->bank);
    free(e);
}

/* Loads the bank. A 32-bit program on 64-bit Windows sees System32 redirected
 * to SysWOW64, which would hide a bank in System32\drivers (where Creative's
 * driver puts it): if the first try fails there, try again without the
 * redirection. The functions are looked up at run time, so the driver still
 * loads on Windows versions without them. */
static ecw_bank *load_bank(const wchar_t *path)
{
    typedef BOOL (WINAPI *iswow_fn)(HANDLE, PBOOL);
    typedef BOOL (WINAPI *disable_fn)(PVOID *);
    typedef BOOL (WINAPI *revert_fn)(PVOID);
    ecw_bank *bank = load_bank_file(path);
    HMODULE k32;
    iswow_fn iswow;
    disable_fn disable;
    revert_fn revert;
    BOOL wow = FALSE;
    PVOID old;

    if (bank || (k32 = GetModuleHandleW(L"kernel32.dll")) == NULL) return bank;
    iswow = (iswow_fn)(void *)GetProcAddress(k32, "IsWow64Process");
    disable = (disable_fn)(void *)GetProcAddress(k32, "Wow64DisableWow64FsRedirection");
    revert = (revert_fn)(void *)GetProcAddress(k32, "Wow64RevertWow64FsRedirection");
    if (iswow && disable && revert && iswow(GetCurrentProcess(), &wow) && wow && disable(&old)) {
        bank = load_bank_file(path);
        revert(old);
    }
    return bank;
}

static void read_settings(settings *st)
{
    HKEY keys[2] = { NULL, NULL };
    if (RegOpenKeyExW(HKEY_CURRENT_USER, SETTINGS, 0, KEY_READ, &keys[0]) != ERROR_SUCCESS) keys[0] = NULL;
    /* The 64-bit view, so 32-bit and 64-bit programs read the same key. */
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, SETTINGS, 0, KEY_READ | KEY_WOW64_64KEY, &keys[1]) != ERROR_SUCCESS)
        keys[1] = NULL;
    bank_path(keys, st->bank, MAX_PATH * 2);
    st->reverb = (int)reg_dword(keys, L"Reverb", 0, 0, 3);
    st->chorus = (int)reg_dword(keys, L"Chorus", 0, 0, 3);
    st->latency = reg_dword(keys, L"Latency", 80, 20, 500);
    if (keys[0]) RegCloseKey(keys[0]);
    if (keys[1]) RegCloseKey(keys[1]);
}

static MMRESULT engine_start(void)
{
    settings st;
    engine *e = (engine *)calloc(1, sizeof(*e));

    if (!e) return MMSYSERR_NOMEM;
    read_settings(&st);
    e->latency = st.latency;
    e->reverb = st.reverb;
    e->chorus = st.chorus;
    wcscpy(e->bank_path, st.bank);

    e->bank = load_bank(st.bank);
    if (!e->bank) {
        engine_free(e);
        return MMSYSERR_ERROR;    /* bank missing or not an ECW file */
    }
    e->synth = ecw_synth_new(e->bank);
    e->stop = CreateEvent(NULL, TRUE, FALSE, NULL);
    if (!e->synth || !e->stop) {
        engine_free(e);
        return MMSYSERR_NOMEM;
    }
    ecw_synth_set_effects(e->synth, e->chorus, e->reverb);
    EnterCriticalSection(&g_qlock);
    g_qhead = g_qtail = 0;
    LeaveCriticalSection(&g_qlock);
    e->thread = CreateThread(NULL, 0, audio_thread, e, 0, NULL);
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
        /* The audio thread is stuck in the sound system: leave the engine
         * allocated rather than free memory it may still use. */
        CloseHandle(e->thread);
        return;
    }
    CloseHandle(e->thread);
    engine_free(e);
}

static void all_notes_off(void)
{
    DWORD ch;
    for (ch = 0; ch < 16; ch++) {
        queue_msg(0xB0 | ch | (64u << 8));      /* sustain off */
        queue_msg(0xB0 | ch | (123u << 8));     /* all notes off */
    }
}

/* GM System On, GS Reset and XG System On reset the synth. */
static int is_reset_sysex(const unsigned char *d, DWORD n)
{
    static const unsigned char gm[] = { 0xF0, 0x7E, 0x7F, 0x09, 0x01, 0xF7 };
    static const unsigned char gs[] = { 0x42, 0x12, 0x40, 0x00, 0x7F, 0x00, 0x41, 0xF7 };
    static const unsigned char xg[] = { 0x4C, 0x00, 0x00, 0x7E, 0x00, 0xF7 };
    if (n >= 6 && d[0] == 0xF0 && d[1] == 0x7E && memcmp(d + 3, gm + 3, 3) == 0) return 1;    /* any device ID */
    if (n >= 11 && d[0] == 0xF0 && d[1] == 0x41 && memcmp(d + 3, gs, 8) == 0) return 1;
    if (n >= 9 && d[0] == 0xF0 && d[1] == 0x43 && (d[2] & 0xF0) == 0x10 && memcmp(d + 3, xg, 6) == 0) return 1;
    return 0;
}

/* Data bytes that follow a status byte; -1 for SysEx and real-time. */
static int data_len(BYTE st)
{
    if (st < 0xF0) return (st & 0xE0) == 0xC0 ? 1 : 2;    /* program change, channel pressure: 1 */
    switch (st) {
    case 0xF1: case 0xF3: return 1;
    case 0xF2: return 2;
    case 0xF0: case 0xF7: return -1;
    default: return st >= 0xF8 ? -1 : 0;                   /* F4-F6 tune request etc.: none */
    }
}

/* A short message: queues it, applying running status if it has no status byte. */
static void short_msg(client *c, DWORD m)
{
    BYTE st = (BYTE)(m & 0xFF);
    if (st >= 0xF8) return;                               /* real-time: nothing for the synth */
    if (!(st & 0x80)) {                                   /* running status: the bytes shift up */
        if (!c || !c->running) return;
        m = (m << 8) | c->running;
        st = c->running;
    } else if (st < 0xF0) {
        if (c) c->running = st;
    } else {
        if (c) c->running = 0;                            /* system common cancels running status */
        return;
    }
    queue_msg(m & 0xFFFFFF);
}

/* A long message: any mix of SysEx and ordinary MIDI bytes, as sent by the MCI
 * sequencer (which packs whole stretches of a song into long messages). */
static void long_msg(client *c, const BYTE *d, DWORD n)
{
    DWORD i = 0;
    BYTE run = c ? c->running : 0;
    while (i < n) {
        BYTE b = d[i];
        int need;
        if (b >= 0xF8) { i++; continue; }                 /* real-time, may appear anywhere */
        if (b == 0xF0) {                                  /* SysEx up to F7 */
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
            if (b >= 0xF0) {                              /* system common: skip its data */
                need = data_len(b);
                run = 0;
                i += need > 0 ? (DWORD)need : 0;
                continue;
            }
            run = b;
        } else if (!run) {
            i++;                                          /* stray data byte */
            continue;
        }
        need = data_len(run);
        if (i + (DWORD)need > n) break;                   /* message cut off at the end */
        if (need == 1) queue_msg(run | ((DWORD)d[i] << 8));
        else queue_msg(run | ((DWORD)d[i] << 8) | ((DWORD)d[i + 1] << 16));
        i += (DWORD)need;
    }
    if (c) c->running = run;
}

static DWORD get_caps(void *out, DWORD size)
{
    MIDIOUTCAPSW caps;
    if (!out) return MMSYSERR_INVALPARAM;
    memset(&caps, 0, sizeof(caps));
    caps.wMid = 0xFFFF;                 /* MM_UNMAPPED */
    caps.wPid = 0xFFFF;
    caps.vDriverVersion = 0x0100;
    wcsncpy(caps.szPname, DEVICE_NAME, MAXPNAMELEN - 1);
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
        const ecw_midiopendesc *d = (const ecw_midiopendesc *)p1;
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
        *(DWORD *)p1 = (DWORD)g_volume;
        return MMSYSERR_NOERROR;
    case MODM_SETVOLUME:
        InterlockedExchange(&g_volume, (LONG)p1);
        return MMSYSERR_NOERROR;
    case MODM_PREPARE:
    case MODM_UNPREPARE:
    default:
        return MMSYSERR_NOTSUPPORTED;    /* WinMM prepares headers itself */
    }
}

LRESULT CALLBACK DriverProc(DWORD_PTR id, HDRVR drv, UINT msg, LPARAM p1, LPARAM p2)
{
    switch (msg) {
    case DRV_LOAD:
    case DRV_ENABLE:
    case DRV_OPEN:
    case DRV_CLOSE:
    case DRV_DISABLE:
        return 1;
    case DRV_FREE:
        EnterCriticalSection(&g_lock);
        engine_stop();
        LeaveCriticalSection(&g_lock);
        return 1;
    case DRV_QUERYCONFIGURE:
        return 0;
    case DRV_INSTALL:
    case DRV_REMOVE:
        return DRVCNF_OK;
    default:
        return DefDriverProc(id, drv, msg, p1, p2);
    }
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved)
{
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(inst);
        InitializeCriticalSection(&g_lock);
        InitializeCriticalSection(&g_qlock);
    } else if (reason == DLL_PROCESS_DETACH) {
        DeleteCriticalSection(&g_qlock);
        DeleteCriticalSection(&g_lock);
    }
    return TRUE;
}
