/*
 * smf - Standard MIDI File loader shared by the tools. See smf.h.
 */

#ifdef _MSC_VER
#define _CRT_SECURE_NO_WARNINGS
#endif

#include "smf.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    unsigned long tick;
    unsigned      order;       /* file order, keeps equal-time events stable */
    unsigned char status, d1, d2;
    unsigned long tempo;       /* status 0xFF: microseconds per quarter note */
} raw_event;

typedef struct {
    raw_event *e;
    size_t     n, cap;
} raw_list;

static int add_event(raw_list *l, const raw_event *ev)
{
    if (l->n == l->cap) {
        size_t cap = l->cap ? l->cap * 2 : 4096;
        raw_event *e = (raw_event *)realloc(l->e, cap * sizeof(raw_event));
        if (!e) return 0;
        l->e = e;
        l->cap = cap;
    }
    l->e[l->n++] = *ev;
    return 1;
}

static unsigned long be32(const unsigned char *p)
{
    return ((unsigned long)p[0] << 24) | ((unsigned long)p[1] << 16) | ((unsigned long)p[2] << 8) | p[3];
}

static int read_vlq(const unsigned char **p, const unsigned char *end, unsigned long *v)
{
    int i;
    *v = 0;
    for (i = 0; i < 4; i++) {
        if (*p >= end) return 0;
        *v = (*v << 7) | (**p & 0x7F);
        if (!(*(*p)++ & 0x80)) return 1;
    }
    return 0;
}

/* Parses one MTrk chunk body into events. Returns 0 on a malformed track. */
static int parse_track(const unsigned char *p, const unsigned char *end, raw_list *out)
{
    unsigned long tick = 0;
    unsigned char running = 0;
    while (p < end) {
        unsigned long delta, len;
        unsigned char st;
        raw_event ev;
        if (!read_vlq(&p, end, &delta)) return 0;
        tick += delta;
        if (p >= end) return 0;
        st = *p;
        if (st & 0x80) p++;
        else if (running) st = running;
        else return 0;
        memset(&ev, 0, sizeof(ev));
        ev.tick = tick;
        ev.order = (unsigned)out->n;
        if (st == 0xFF) {
            unsigned char type;
            if (p >= end) return 0;
            type = *p++;
            if (!read_vlq(&p, end, &len) || len > (unsigned long)(end - p)) return 0;
            if (type == 0x51 && len == 3) {
                ev.status = 0xFF;
                ev.tempo = ((unsigned long)p[0] << 16) | ((unsigned long)p[1] << 8) | p[2];
                if (!add_event(out, &ev)) return 0;
            }
            if (type == 0x2F) return 1;
            p += len;
            running = 0;
        } else if (st == 0xF0 || st == 0xF7) {
            if (!read_vlq(&p, end, &len) || len > (unsigned long)(end - p)) return 0;
            p += len;
            running = 0;
        } else if (st >= 0xF0) {
            running = 0;    /* stray system message */
        } else {
            unsigned need = ((st & 0xF0) == 0xC0 || (st & 0xF0) == 0xD0) ? 1 : 2;
            if ((size_t)(end - p) < need) return 0;
            ev.status = st;
            ev.d1 = p[0] & 0x7F;
            ev.d2 = need == 2 ? p[1] & 0x7F : 0;
            p += need;
            running = st;
            if (!add_event(out, &ev)) return 0;
        }
    }
    return 1;
}

static int cmp_event(const void *a, const void *b)
{
    const raw_event *x = (const raw_event *)a, *y = (const raw_event *)b;
    if (x->tick != y->tick) return x->tick < y->tick ? -1 : 1;
    return x->order < y->order ? -1 : x->order > y->order;
}

static unsigned char *read_file(const char *path, size_t *size)
{
    FILE *f = fopen(path, "rb");
    unsigned char *d;
    long n;
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0 || (n = ftell(f)) < 0 || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return NULL;
    }
    d = (unsigned char *)malloc(n ? (size_t)n : 1);
    if (d && fread(d, 1, (size_t)n, f) != (size_t)n) {
        free(d);
        d = NULL;
    }
    fclose(f);
    *size = (size_t)n;
    return d;
}

int smf_load(const char *path, smf_song *song, char *err, size_t errsz)
{
    raw_list ev = { NULL, 0, 0 };
    size_t size, pos, i, n;
    unsigned ntracks, t, division;
    unsigned long last_tick = 0;
    double now = 0.0, tempo = 500000.0;
    unsigned char *d = read_file(path, &size);

    song->e = NULL;
    song->n = 0;
    if (!d) { snprintf(err, errsz, "cannot read %s", path); return 0; }
    if (size < 14 || memcmp(d, "MThd", 4) != 0 || be32(d + 4) < 6) {
        snprintf(err, errsz, "%s is not a Standard MIDI File", path);
        free(d);
        return 0;
    }
    ntracks = (unsigned)((d[10] << 8) | d[11]);
    division = (unsigned)((d[12] << 8) | d[13]);
    if (division & 0x8000 || division == 0) {
        snprintf(err, errsz, "%s: SMPTE time division is not supported", path);
        free(d);
        return 0;
    }
    pos = 8 + be32(d + 4);
    for (t = 0; t < ntracks && pos + 8 <= size; t++) {
        unsigned long len = be32(d + pos + 4);
        if (len > size - pos - 8) len = (unsigned long)(size - pos - 8);    /* truncated file */
        if (memcmp(d + pos, "MTrk", 4) == 0 && !parse_track(d + pos + 8, d + pos + 8 + len, &ev))
            fprintf(stderr, "warning: %s: track %u is malformed; using the events before the error\n", path, t);
        pos += 8 + len;
    }
    free(d);
    qsort(ev.e, ev.n, sizeof(raw_event), cmp_event);

    /* Apply the tempo map; tempo events themselves are not kept. */
    song->e = (smf_event *)malloc((ev.n ? ev.n : 1) * sizeof(smf_event));
    if (!song->e) {
        free(ev.e);
        snprintf(err, errsz, "out of memory");
        return 0;
    }
    for (i = n = 0; i < ev.n; i++) {
        now += (double)(ev.e[i].tick - last_tick) * tempo / 1e6 / division;
        last_tick = ev.e[i].tick;
        if (ev.e[i].status == 0xFF) {
            tempo = (double)ev.e[i].tempo;
            continue;
        }
        song->e[n].time = now;
        song->e[n].status = ev.e[i].status;
        song->e[n].d1 = ev.e[i].d1;
        song->e[n].d2 = ev.e[i].d2;
        n++;
    }
    song->n = n;
    free(ev.e);
    return 1;
}

void smf_free(smf_song *song)
{
    free(song->e);
    song->e = NULL;
    song->n = 0;
}
