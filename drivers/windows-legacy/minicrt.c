/*
 * minicrt - the few C runtime functions the legacy driver and its tool need,
 * for building without the C runtime. The Visual C++ runtime of current
 * compilers needs Windows Vista; these need nothing newer than Windows NT 3.1
 * (HeapAlloc and friends from kernel32, and the x87 FPU).
 *
 * x86 only. Compiled with /arch:IA32 so floating point stays on the x87.
 *
 * The library's file reading (ecw_open_file) is stubbed out: the driver and
 * the tool read banks with CreateFile and hand them to ecw_open_memory.
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>

#pragma function(memset, memcpy, memcmp, memmove)

int _fltused = 0x9875;    /* the linker wants it when floating point is used */

/* ---- memory ------------------------------------------------------------ */

void *malloc(size_t n) { return HeapAlloc(GetProcessHeap(), 0, n ? n : 1); }
void *calloc(size_t n, size_t m) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, n * m ? n * m : 1); }
void free(void *p) { if (p) HeapFree(GetProcessHeap(), 0, p); }
void *realloc(void *p, size_t n)
{
    if (!p) return malloc(n);
    if (!n) { free(p); return NULL; }
    return HeapReAlloc(GetProcessHeap(), 0, p, n);
}

void *memset(void *d, int c, size_t n)
{
    unsigned char *p = (unsigned char *)d;
    while (n--) *p++ = (unsigned char)c;
    return d;
}

void *memcpy(void *d, const void *s, size_t n)
{
    unsigned char *p = (unsigned char *)d;
    const unsigned char *q = (const unsigned char *)s;
    while (n--) *p++ = *q++;
    return d;
}

void *memmove(void *d, const void *s, size_t n)
{
    unsigned char *p = (unsigned char *)d;
    const unsigned char *q = (const unsigned char *)s;
    if (p < q) { while (n--) *p++ = *q++; }
    else { p += n; q += n; while (n--) *--p = *--q; }
    return d;
}

int memcmp(const void *a, const void *b, size_t n)
{
    const unsigned char *p = (const unsigned char *)a, *q = (const unsigned char *)b;
    for (; n; n--, p++, q++) if (*p != *q) return *p < *q ? -1 : 1;
    return 0;
}

size_t strlen(const char *s) { const char *p = s; while (*p) p++; return (size_t)(p - s); }

/* ---- math on the x87 ---------------------------------------------------- */

double floor(double x)
{
    unsigned short cw, down;
    __asm {
        fnstcw cw
        mov ax, cw
        and ax, 0F3FFh
        or ax, 0400h        ; round toward minus infinity
        mov down, ax
        fldcw down
        fld x
        frndint
        fldcw cw
        fstp x
    }
    return x;
}

/* x ** y for x > 0 (all the library needs), as 2 ** (y * log2 x). */
double pow(double x, double y)
{
    double r;
    if (x == 0.0) return y == 0.0 ? 1.0 : 0.0;
    __asm {
        fld y
        fld x
        fyl2x               ; y * log2(x)
        fld st(0)
        frndint             ; integer part
        fsub st(1), st(0)   ; st1 = fraction
        fxch st(1)
        f2xm1               ; 2^fraction - 1
        fld1
        faddp st(1), st(0)
        fscale              ; * 2^integer
        fstp st(1)
        fstp r
    }
    return r;
}

/* Rounds with the current mode (to nearest, by default), like lrint. */
long lrint(double x)
{
    long r;
    __asm {
        fld x
        fistp r
    }
    return r;
}

long lrintf(float x) { return lrint(x); }

double fabs(double x) { return x < 0 ? -x : x; }

/* ---- compiler helpers --------------------------------------------------- */

/* Float to 64-bit integer, truncating: the code MSVC calls for casts. */
__declspec(naked) void _ftol2(void)
{
    __asm {
        sub esp, 12
        fnstcw [esp + 8]
        mov ax, [esp + 8]
        or ax, 0C00h        ; round toward zero
        mov [esp + 10], ax
        fldcw [esp + 10]
        fistp qword ptr [esp]
        fldcw [esp + 8]
        mov eax, [esp]
        mov edx, [esp + 4]
        add esp, 12
        ret
    }
}
__declspec(naked) void _ftol2_sse(void) { __asm jmp _ftol2 }
__declspec(naked) void _ftol(void) { __asm jmp _ftol2 }

/* Float to unsigned: values used here fit in 63 bits, so the signed
 * conversion is enough. */
__declspec(naked) void _ftoul2_legacy(void) { __asm jmp _ftol2 }
__declspec(naked) void _ftoui3(void) { __asm jmp _ftol2 }
__declspec(naked) void _ftol3(void) { __asm jmp _ftol2 }
__declspec(naked) void _ftoul3(void) { __asm jmp _ftol2 }

/* Stack probe for functions with more than a page of locals. */
__declspec(naked) void _chkstk(void)
{
    __asm {
        push ecx
        lea ecx, [esp + 8]      ; the caller's stack pointer before the call
    probe:
        cmp eax, 1000h
        jb last
        sub ecx, 1000h
        test [ecx], eax         ; touch the guard page
        sub eax, 1000h
        jmp probe
    last:
        sub ecx, eax
        test [ecx], eax
        mov eax, esp
        mov esp, ecx            ; new stack pointer
        mov ecx, [eax]          ; restore ecx
        mov eax, [eax + 4]      ; return address
        jmp eax
    }
}
__declspec(naked) void _alloca_probe(void) { __asm jmp _chkstk }

/* ---- formatting ---------------------------------------------------------- */

/* A small vsnprintf: %s %d %i %u %x %X %c %%, with l, z and h size flags and
 * a width. Enough for the library's error messages. */
static int fmt(char *out, size_t n, const char *f, va_list ap)
{
    size_t o = 0;
#define PUT(ch) do { if (o + 1 < n) out[o] = (ch); o++; } while (0)
    for (; *f; f++) {
        char num[24];
        int width = 0, len = 0, neg = 0, i;
        unsigned long v;
        const char *s;
        if (*f != '%') { PUT(*f); continue; }
        f++;
        while (*f >= '0' && *f <= '9') width = width * 10 + (*f++ - '0');
        while (*f == 'l' || *f == 'z' || *f == 'h') f++;
        switch (*f) {
        case 's':
            s = va_arg(ap, const char *);
            if (!s) s = "(null)";
            for (i = 0; s[i]; i++) {}
            for (; i < width; width--) PUT(' ');
            while (*s) PUT(*s++);
            continue;
        case 'c':
            PUT((char)va_arg(ap, int));
            continue;
        case 'd': case 'i': {
            long sv = va_arg(ap, long);
            if (sv < 0) { neg = 1; v = (unsigned long)-sv; } else v = (unsigned long)sv;
            do { num[len++] = (char)('0' + v % 10); v /= 10; } while (v);
            break;
        }
        case 'u':
            v = va_arg(ap, unsigned long);
            do { num[len++] = (char)('0' + v % 10); v /= 10; } while (v);
            break;
        case 'x': case 'X': {
            const char *d = *f == 'x' ? "0123456789abcdef" : "0123456789ABCDEF";
            v = va_arg(ap, unsigned long);
            do { num[len++] = d[v & 15]; v >>= 4; } while (v);
            break;
        }
        case '%':
            PUT('%');
            continue;
        default:
            if (!*f) f--;
            continue;
        }
        if (neg) num[len++] = '-';
        for (i = len; i < width; i++) PUT(' ');
        while (len) PUT(num[--len]);
    }
    if (n) out[o < n ? o : n - 1] = 0;
#undef PUT
    return (int)o;
}

/* The C runtime headers implement vsnprintf and its relatives inline on top
 * of this one function. */
int __cdecl __stdio_common_vsprintf(unsigned __int64 options, char *buf, size_t n, const char *f,
                                    _locale_t locale, va_list ap)
{
    (void)options; (void)locale;
    return fmt(buf, n, f, ap);
}

/* ---- file reading: not used (banks are read with CreateFile) ------------ */

FILE *__cdecl fopen(const char *path, const char *mode) { (void)path; (void)mode; return NULL; }
int __cdecl fclose(FILE *f) { (void)f; return -1; }
int __cdecl fseek(FILE *f, long off, int whence) { (void)f; (void)off; (void)whence; return -1; }
long __cdecl ftell(FILE *f) { (void)f; return -1; }
size_t __cdecl fread(void *p, size_t s, size_t n, FILE *f) { (void)p; (void)s; (void)n; (void)f; return 0; }
