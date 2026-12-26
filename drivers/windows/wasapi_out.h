/*
 * wasapi_out - blocking 16-bit stereo output through WASAPI shared mode
 * (Windows Vista and later). The engine converts the synth's 22050 Hz to the
 * device's rate (AUTOCONVERTPCM).
 *
 * Call from a thread that has initialized COM.
 */

#ifndef ECW_WASAPI_OUT_H
#define ECW_WASAPI_OUT_H

#include <stddef.h>
#include <stdint.h>
#include <windows.h>

typedef struct wasapi_out wasapi_out;

/* Opens the default render device. Returns NULL if WASAPI is unavailable or fails. */
wasapi_out *wasapi_open(unsigned rate, unsigned latency_ms);

/* Writes frames, waiting for room. Returns 1 on success, 0 if stop was
 * signaled, -1 on a device error (the caller may reopen). */
int wasapi_write(wasapi_out *w, const int16_t *frames, size_t count, HANDLE stop);

void wasapi_close(wasapi_out *w);

#endif /* ECW_WASAPI_OUT_H */
