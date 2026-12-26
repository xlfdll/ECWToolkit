/*
 * ECWConvert - convert Ensoniq / Creative AudioPCI wavetable banks (.ECW)
 * between the v2 layout (Ensoniq, 1997) and the v3 layout (Creative, 1999).
 *
 * The two layouts hold the same data. The only difference is where the
 * sample section starts:
 *
 *   v2: the sample section follows the previous section directly, so it
 *       can start at any offset.
 *   v3: 1-3 filler bytes (0xEE) are inserted so the sample section starts
 *       on a 4-byte boundary.
 *
 * The directory entry that points to the sample section is updated to
 * match. Offsets inside the sample section are relative to its start, so
 * nothing else changes. Header text (copyright, description, file name)
 * is left as it is.
 *
 * Written in ANSI C89 with no dependencies, so it builds with any C
 * compiler, from 16-bit DOS compilers to current GCC, Clang and MSVC.
 * The file is streamed, never loaded whole, and all multi-byte values are
 * read and written as little-endian regardless of the host byte order.
 */

#ifdef _MSC_VER
#define _CRT_SECURE_NO_WARNINGS  /* fopen is standard C; silence MSVC */
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ECW_VERSION "1.0"
#define ECW_COPYRIGHT "(C) 2026 Xlfdll Workstation"

#define HDR_MAGIC        0x00L  /* "ECLW" */
#define HDR_DIR_OFFSET   0x08L  /* u32: directory offset */
#define DIR_MAX_SIZE     0x10000L
#define SAMPLE_TAG       0x10UL /* first u32 of the sample section */
#define PAD_BYTE         0xEE
#define COPY_CHUNK       16384

typedef unsigned long u32;      /* at least 32 bits on every C89 compiler */

typedef struct {
    u32 file_size;
    u32 dir_offset;
    u32 first_section;  /* offset of the first section, right after the directory */
    u32 ptr_field;      /* file offset of the sample-section pointer */
    u32 sample_offset;  /* where the sample section starts */
    u32 sample_size;    /* size of the sample section */
    u32 pad;            /* filler bytes before the sample section */
    char text[3][65];   /* copyright, description, internal file name */
} EcwInfo;

static u32 get32(const unsigned char *p)
{
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

static void put32(unsigned char *p, u32 v)
{
    p[0] = (unsigned char)(v & 0xFF);
    p[1] = (unsigned char)((v >> 8) & 0xFF);
    p[2] = (unsigned char)((v >> 16) & 0xFF);
    p[3] = (unsigned char)((v >> 24) & 0xFF);
}

static int read_at(FILE *f, u32 offset, unsigned char *buf, size_t len)
{
    if (fseek(f, (long)offset, SEEK_SET) != 0) return 0;
    return fread(buf, 1, len, f) == len;
}

static void read_text(FILE *f, u32 offset, char *out, size_t max)
{
    size_t i;
    unsigned char buf[64];

    out[0] = '\0';
    if (max > sizeof(buf)) max = sizeof(buf);
    if (!read_at(f, offset, buf, max)) return;
    for (i = 0; i < max && buf[i] != 0; i++)
        out[i] = (buf[i] >= 0x20 && buf[i] < 0x7F) ? (char)buf[i]
               : (buf[i] == 0xA9 ? 'c' : '?');
    out[i] = '\0';
}

/*
 * Parse the header and find the sample section. Returns NULL on success,
 * or a message describing why the file is not a supported bank.
 */
static const char *ecw_parse(FILE *f, EcwInfo *info)
{
    unsigned char hdr[16];
    unsigned char *dir;
    u32 dir_len, p, k;
    long end;
    int found;

    memset(info, 0, sizeof(*info));

    if (fseek(f, 0L, SEEK_END) != 0 || (end = ftell(f)) < 0)
        return "cannot determine file size";
    info->file_size = (u32)end;

    if (!read_at(f, HDR_MAGIC, hdr, sizeof(hdr)) || memcmp(hdr, "ECLW", 4) != 0)
        return "not an ECW wavetable bank (no ECLW signature)";

    info->dir_offset = get32(hdr + HDR_DIR_OFFSET);
    if (info->dir_offset < sizeof(hdr) || info->dir_offset + 8 > info->file_size)
        return "directory offset is out of range";

    if (!read_at(f, info->dir_offset, hdr, 8))
        return "cannot read directory";
    info->first_section = get32(hdr + 4);
    if (info->first_section < info->dir_offset + 16 ||
        info->first_section - info->dir_offset > DIR_MAX_SIZE ||
        info->first_section > info->file_size)
        return "unexpected directory layout";

    /* The last directory entry (offset, size) is the sample section. */
    info->ptr_field     = info->first_section - 8;
    dir_len             = info->first_section - info->dir_offset;
    dir = (unsigned char *)malloc((size_t)dir_len);
    if (dir == NULL) return "out of memory";
    if (!read_at(f, info->dir_offset, dir, (size_t)dir_len)) {
        free(dir);
        return "cannot read directory";
    }

    info->sample_offset = get32(dir + (info->ptr_field - info->dir_offset));
    info->sample_size   = get32(dir + (info->ptr_field - info->dir_offset) + 4);

    if (info->sample_offset < info->first_section ||
        info->sample_offset + info->sample_size != info->file_size) {
        free(dir);
        return "sample section does not end at the end of the file";
    }

    if (!read_at(f, info->sample_offset, hdr, 8) ||
        get32(hdr) != SAMPLE_TAG || get32(hdr + 4) != info->sample_size) {
        free(dir);
        return "sample section header is not recognized";
    }

    /*
     * Find where the previous section ends: some other directory entry
     * (offset, size) ends 0-3 bytes before the sample section. Whatever
     * lies between is filler.
     */
    found = 0;
    for (k = 0; k <= 3 && !found; k++) {
        if (k > info->sample_offset - info->first_section) break;
        for (p = 4; p + 8 <= info->ptr_field - info->dir_offset; p += 4) {
            u32 off = get32(dir + p), size = get32(dir + p + 4);
            if (off >= info->first_section && off + size == info->sample_offset - k) {
                found = 1;
                info->pad = k;
                break;
            }
        }
    }
    free(dir);
    if (!found)
        return "cannot locate the end of the section before the samples";

    if (info->pad > 0) {
        if (!read_at(f, info->sample_offset - info->pad, hdr, (size_t)info->pad))
            return "cannot read filler bytes";
        for (k = 0; k < info->pad; k++)
            if (hdr[k] != PAD_BYTE)
                return "bytes before the sample section are not 0xEE filler";
    }

    read_text(f, 0x10, info->text[0], 64);
    read_text(f, 0x60, info->text[1], 64);
    read_text(f, 0xB0, info->text[2], 64);
    return NULL;
}

/* Layout name: v2 means no filler, v3 means aligned with filler. */
static const char *layout_name(const EcwInfo *info)
{
    if (info->pad > 0) return "v3 (aligned, padded)";
    if (info->sample_offset % 4 == 0) return "v2 = v3 (already aligned, no padding needed)";
    return "v2 (unaligned, unpadded)";
}

static int copy_range(FILE *in, FILE *out, u32 len)
{
    static unsigned char buf[COPY_CHUNK];
    while (len > 0) {
        size_t n = len > COPY_CHUNK ? COPY_CHUNK : (size_t)len;
        if (fread(buf, 1, n, in) != n || fwrite(buf, 1, n, out) != n) return 0;
        len -= (u32)n;
    }
    return 1;
}

static int cmd_info(int argc, char **argv)
{
    int i, rc = 0;

    for (i = 0; i < argc; i++) {
        EcwInfo info;
        const char *err;
        FILE *f = fopen(argv[i], "rb");

        if (f == NULL) {
            fprintf(stderr, "%s: cannot open file\n", argv[i]);
            rc = 1;
            continue;
        }
        err = ecw_parse(f, &info);
        fclose(f);
        if (err != NULL) {
            fprintf(stderr, "%s: %s\n", argv[i], err);
            rc = 1;
            continue;
        }
        printf("%s\n", argv[i]);
        printf("  Copyright      : %s\n", info.text[0]);
        printf("  Description    : %s\n", info.text[1]);
        printf("  Internal name  : %s\n", info.text[2]);
        printf("  File size      : %lu bytes\n", info.file_size);
        printf("  Sample section : offset 0x%lX, size 0x%lX\n",
               info.sample_offset, info.sample_size);
        printf("  Filler bytes   : %lu\n", info.pad);
        printf("  Layout         : %s\n", layout_name(&info));
        if (i + 1 < argc) printf("\n");
    }
    return rc;
}

static int cmd_convert(int to_v3, const char *in_path, const char *out_path, int force)
{
    EcwInfo info;
    const char *err;
    FILE *in, *out;
    unsigned char ptr[4];
    unsigned char filler[3];
    u32 keep, new_pad, new_offset, k;
    int ok;

    if (strcmp(in_path, out_path) == 0) {
        fprintf(stderr, "Input and output must be different files.\n");
        return 1;
    }

    in = fopen(in_path, "rb");
    if (in == NULL) {
        fprintf(stderr, "%s: cannot open file\n", in_path);
        return 1;
    }
    err = ecw_parse(in, &info);
    if (err != NULL) {
        fprintf(stderr, "%s: %s\n", in_path, err);
        fclose(in);
        return 1;
    }

    keep    = info.sample_offset - info.pad;  /* bytes before any filler */
    new_pad = to_v3 ? (4 - keep % 4) % 4 : 0;
    new_offset = keep + new_pad;

    if (!force) {
        FILE *probe = fopen(out_path, "rb");
        if (probe != NULL) {
            fclose(probe);
            fprintf(stderr, "%s already exists (use -f to overwrite).\n", out_path);
            fclose(in);
            return 1;
        }
    }

    if (new_pad == info.pad)
        printf("%s is already in the %s layout; copying unchanged.\n",
               in_path, to_v3 ? "v3" : "v2");

    out = fopen(out_path, "wb");
    if (out == NULL) {
        fprintf(stderr, "%s: cannot create file\n", out_path);
        fclose(in);
        return 1;
    }

    for (k = 0; k < sizeof(filler); k++) filler[k] = PAD_BYTE;
    put32(ptr, new_offset);

    ok = fseek(in, 0L, SEEK_SET) == 0
      && copy_range(in, out, info.ptr_field)                         /* header and directory */
      && fwrite(ptr, 1, 4, out) == 4                                 /* new sample pointer */
      && fseek(in, (long)(info.ptr_field + 4), SEEK_SET) == 0
      && copy_range(in, out, keep - info.ptr_field - 4)             /* other sections */
      && (new_pad == 0 || fwrite(filler, 1, (size_t)new_pad, out) == new_pad)
      && fseek(in, (long)info.sample_offset, SEEK_SET) == 0
      && copy_range(in, out, info.sample_size);                      /* sample section */

    fclose(in);
    if (fclose(out) != 0) ok = 0;
    if (!ok) {
        fprintf(stderr, "%s: write failed\n", out_path);
        remove(out_path);
        return 1;
    }

    printf("%s -> %s (%s layout)\n", in_path, out_path, to_v3 ? "v3" : "v2");
    printf("  Sample section : 0x%lX -> 0x%lX\n", info.sample_offset, new_offset);
    printf("  File size      : %lu -> %lu bytes\n",
           info.file_size, info.file_size - info.pad + new_pad);
    return 0;
}

static void usage(void)
{
    printf("ECWConvert - AudioPCI Wavetable Bank (.ECW) Layout Converter\nVersion " ECW_VERSION "\n" ECW_COPYRIGHT "\n\n"
           "Usage:\n"
           "  ecwconvert info FILE...              Show a bank's header and layout\n"
           "  ecwconvert v2 [-f] INPUT OUTPUT      Convert to the v2 layout (Ensoniq, 1997)\n"
           "  ecwconvert v3 [-f] INPUT OUTPUT      Convert to the v3 layout (Creative, 1999)\n\n"
           "Options:\n"
           "  -f    Overwrite OUTPUT if it exists\n\n"
           "v2 and v3 hold the same instruments and samples. v3 adds 1-3 filler bytes\n"
           "so the sample section starts on a 4-byte boundary. Header text is not changed.\n");
}

int main(int argc, char **argv)
{
    int i, force = 0, to_v3;
    const char *files[2];
    int nfiles = 0;

    if (argc < 2 || strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0) {
        usage();
        return argc < 2 ? 1 : 0;
    }

    if (strcmp(argv[1], "info") == 0) {
        if (argc < 3) {
            usage();
            return 1;
        }
        return cmd_info(argc - 2, argv + 2);
    }

    if (strcmp(argv[1], "v2") == 0) to_v3 = 0;
    else if (strcmp(argv[1], "v3") == 0) to_v3 = 1;
    else {
        fprintf(stderr, "Unknown command: %s\n\n", argv[1]);
        usage();
        return 1;
    }

    for (i = 2; i < argc; i++) {
        if (strcmp(argv[i], "-f") == 0) force = 1;
        else if (nfiles < 2) files[nfiles++] = argv[i];
        else {
            fprintf(stderr, "Too many arguments.\n\n");
            usage();
            return 1;
        }
    }
    if (nfiles != 2) {
        usage();
        return 1;
    }
    return cmd_convert(to_v3, files[0], files[1], force);
}
