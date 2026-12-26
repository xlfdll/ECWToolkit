/*
 * wasapi_out - blocking PCM output through WASAPI shared mode. See wasapi_out.h.
 */

#define COBJMACROS
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <stdlib.h>
#include <string.h>

#include "wasapi_out.h"

#ifndef AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM
#define AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM 0x80000000
#endif
#ifndef AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY
#define AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY 0x08000000
#endif

/* Defined here so no extra GUID library is needed. */
static const GUID ecw_CLSID_MMDeviceEnumerator =
    { 0xBCDE0395, 0xE52F, 0x467C, { 0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E } };
static const GUID ecw_IID_IMMDeviceEnumerator =
    { 0xA95664D2, 0x9614, 0x4F35, { 0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6 } };
static const GUID ecw_IID_IAudioClient =
    { 0x1CB9AD4C, 0xDBFA, 0x4C32, { 0xB1, 0x78, 0xC2, 0xF5, 0x68, 0xA7, 0x03, 0xB2 } };
static const GUID ecw_IID_IAudioRenderClient =
    { 0xF294ACFC, 0x3146, 0x4483, { 0xA7, 0xBF, 0xAD, 0xDC, 0xA7, 0xC2, 0x60, 0xE2 } };

struct wasapi_out {
    IAudioClient       *client;
    IAudioRenderClient *render;
    HANDLE              event;
    UINT32              frames;     /* buffer size */
    int                 started;
};

wasapi_out *wasapi_open(unsigned rate, unsigned latency_ms)
{
    wasapi_out *w = (wasapi_out *)calloc(1, sizeof(*w));
    IMMDeviceEnumerator *en = NULL;
    IMMDevice *dev = NULL;
    WAVEFORMATEX fmt;
    HRESULT hr;

    if (!w) return NULL;
    hr = CoCreateInstance(&ecw_CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL, &ecw_IID_IMMDeviceEnumerator,
                          (void **)&en);
    if (SUCCEEDED(hr)) hr = IMMDeviceEnumerator_GetDefaultAudioEndpoint(en, eRender, eConsole, &dev);
    if (SUCCEEDED(hr)) hr = IMMDevice_Activate(dev, &ecw_IID_IAudioClient, CLSCTX_ALL, NULL, (void **)&w->client);
    if (dev) IMMDevice_Release(dev);
    if (en) IMMDeviceEnumerator_Release(en);
    if (SUCCEEDED(hr)) {
        memset(&fmt, 0, sizeof(fmt));
        fmt.wFormatTag = WAVE_FORMAT_PCM;
        fmt.nChannels = 2;
        fmt.nSamplesPerSec = rate;
        fmt.wBitsPerSample = 16;
        fmt.nBlockAlign = 4;
        fmt.nAvgBytesPerSec = rate * 4;
        hr = IAudioClient_Initialize(w->client, AUDCLNT_SHAREMODE_SHARED,
                                     AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                                         AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                                     (REFERENCE_TIME)latency_ms * 10000, 0, &fmt, NULL);
    }
    if (SUCCEEDED(hr)) {
        w->event = CreateEvent(NULL, FALSE, FALSE, NULL);
        hr = w->event ? IAudioClient_SetEventHandle(w->client, w->event) : E_OUTOFMEMORY;
    }
    if (SUCCEEDED(hr)) hr = IAudioClient_GetBufferSize(w->client, &w->frames);
    if (SUCCEEDED(hr)) hr = IAudioClient_GetService(w->client, &ecw_IID_IAudioRenderClient, (void **)&w->render);
    if (FAILED(hr)) {
        wasapi_close(w);
        return NULL;
    }
    return w;
}

int wasapi_write(wasapi_out *w, const int16_t *frames, size_t count, HANDLE stop)
{
    HANDLE wait[2];
    wait[0] = stop;
    wait[1] = w->event;
    while (count) {
        UINT32 pad, room;
        BYTE *data;
        HRESULT hr = IAudioClient_GetCurrentPadding(w->client, &pad);
        if (FAILED(hr)) return -1;
        room = w->frames - pad;
        if (room == 0) {
            if (!w->started) {
                if (FAILED(IAudioClient_Start(w->client))) return -1;
                w->started = 1;
            }
            if (WaitForMultipleObjects(2, wait, FALSE, 200) == WAIT_OBJECT_0) return 0;
            continue;
        }
        if (room > count) room = (UINT32)count;
        hr = IAudioRenderClient_GetBuffer(w->render, room, &data);
        if (FAILED(hr)) return -1;
        memcpy(data, frames, (size_t)room * 4);
        hr = IAudioRenderClient_ReleaseBuffer(w->render, room, 0);
        if (FAILED(hr)) return -1;
        frames += (size_t)room * 2;
        count -= room;
    }
    return 1;
}

void wasapi_close(wasapi_out *w)
{
    if (!w) return;
    if (w->client && w->started) IAudioClient_Stop(w->client);
    if (w->render) IAudioRenderClient_Release(w->render);
    if (w->client) IAudioClient_Release(w->client);
    if (w->event) CloseHandle(w->event);
    free(w);
}
