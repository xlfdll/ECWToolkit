/*
 * setpever - marks a PE file as needing Windows NT 3.10 or later, and clears
 * header fields older loaders do not know. Current linkers refuse to write a
 * system version below 5.01 (x86), so the legacy builds are patched after
 * linking.
 *
 *   setpever FILE [MAJOR MINOR]      (default 3 10)
 *
 * It sets the operating system and subsystem versions, clears
 * DllCharacteristics (ASLR, DEP and similar flags, which NT 3.x reads as
 * reserved), and removes the debug directory entry (the linker's POGO and
 * feature records). Built and run on the build machine.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned rd16(const unsigned char *p) { return p[0] | (p[1] << 8); }
static unsigned long rd32(const unsigned char *p) { return p[0] | (p[1] << 8) | ((unsigned long)p[2] << 16) | ((unsigned long)p[3] << 24); }
static void wr16(unsigned char *p, unsigned v) { p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8); }
static void wr32(unsigned char *p, unsigned long v) { wr16(p, (unsigned)(v & 0xFFFF)); wr16(p + 2, (unsigned)(v >> 16)); }

int main(int argc, char **argv)
{
    FILE *f;
    unsigned char *d;
    long n;
    unsigned long pe, opt;
    unsigned major = 3, minor = 10, magic;

    if (argc != 2 && argc != 4) {
        fprintf(stderr, "usage: setpever FILE [MAJOR MINOR]\n");
        return 2;
    }
    if (argc == 4) { major = (unsigned)atoi(argv[2]); minor = (unsigned)atoi(argv[3]); }
    f = fopen(argv[1], "rb");
    if (!f) { perror(argv[1]); return 1; }
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    d = (unsigned char *)malloc((size_t)n);
    if (!d || fread(d, 1, (size_t)n, f) != (size_t)n) { fprintf(stderr, "%s: cannot read\n", argv[1]); return 1; }
    fclose(f);

    if (n < 0x40 || d[0] != 'M' || d[1] != 'Z') { fprintf(stderr, "%s: not a PE file\n", argv[1]); return 1; }
    pe = rd32(d + 0x3C);
    if (pe + 24 + 96 > (unsigned long)n || memcmp(d + pe, "PE\0\0", 4) != 0) { fprintf(stderr, "%s: not a PE file\n", argv[1]); return 1; }
    opt = pe + 24;
    magic = rd16(d + opt);
    if (magic != 0x10B) { fprintf(stderr, "%s: only 32-bit PE files are supported\n", argv[1]); return 1; }

    wr16(d + opt + 40, major);    /* MajorOperatingSystemVersion */
    wr16(d + opt + 42, minor);
    wr16(d + opt + 48, major);    /* MajorSubsystemVersion */
    wr16(d + opt + 50, minor);
    wr16(d + opt + 70, 0);        /* DllCharacteristics */
    if (rd32(d + opt + 92) > 6) { /* NumberOfRvaAndSizes: entry 6 is the debug directory */
        wr32(d + opt + 96 + 6 * 8, 0);
        wr32(d + opt + 96 + 6 * 8 + 4, 0);
    }
    wr32(d + opt + 64, 0);        /* CheckSum: not used for programs and DLLs */

    f = fopen(argv[1], "wb");
    if (!f || fwrite(d, 1, (size_t)n, f) != (size_t)n || fclose(f) != 0) { perror(argv[1]); return 1; }
    printf("%s: needs Windows NT %u.%u or later\n", argv[1], major, minor);
    free(d);
    return 0;
}
