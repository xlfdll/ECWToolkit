# ecwconvert

Converts Ensoniq / Creative AudioPCI wavetable banks (`.ECW`) between the **v2** layout
(Ensoniq, 1997) and the **v3** layout (Creative, 1999).

## What changes

The two layouts hold the same instruments and samples. The only difference is where the
sample section starts:

| Layout | Sample section |
|---|---|
| v2 | Follows the previous section directly, at any offset |
| v3 | Moved to the next 4-byte boundary, with 1–3 filler bytes (`0xEE`) before it |

ECWConvert adds or removes the filler and updates the directory entry that points to the
sample section. Offsets inside the sample section are relative to its start, so nothing
else changes. Header text (copyright, description, internal file name) is left as it is.

For example, `EAPCI2M.ECW` (2 MB Waveset ver 3) converted to v2 is identical to Ensoniq's
`2mg4.ecw` (2 MB Waveset Version 2) apart from that header text.

## Which drivers need which layout

- The NT 4.0 Alpha driver (`eapci40.sys`) reads the bank 1 byte into its buffer, so with the v2
  layout's odd sample offset every 16-bit sample lands on an even address. Give it v2 banks; v3
  banks put the samples on odd addresses.
- Later x86 drivers (for example `sbpci.sys` 5.12.01.5017) load v3 banks directly.

When adding a bank with the driver's "Add Wave Set" button, the control panel copies it to
`%SystemRoot%\System32`. A bank copied from a CD keeps its read-only attribute, and a read-only
copy left there by an earlier attempt makes the next copy fail ("There was an error copying the
.ECW file", shown garbled by the Alpha driver). Clear the attribute on both files with
`attrib -r`, or delete the old copy, and add the bank again.

## Usage

```
ecwconvert info FILE...              Show a bank's header and layout
ecwconvert v2 [-f] INPUT OUTPUT      Convert to the v2 layout
ecwconvert v3 [-f] INPUT OUTPUT      Convert to the v3 layout
```

`-f` overwrites OUTPUT if it already exists. If the sample section already starts on a
4-byte boundary without filler, v2 and v3 are the same and the file is copied unchanged.

```
$ ecwconvert info EAPCI8M.ECW
EAPCI8M.ECW
  Copyright      : Copyright c 1999, Creative Technology Ltd.
  Description    : 8 MB GM/GS Waveset ver 5
  Internal name  : 8MEG_R_5.ECW
  File size      : 8292462 bytes
  Sample section : offset 0xC440, size 0x7DC42E
  Filler bytes   : 3
  Layout         : v3 (aligned, padded)

$ ecwconvert v2 EAPCI8M.ECW EAPCI8M_v2.ECW
EAPCI8M.ECW -> EAPCI8M_v2.ECW (v2 layout)
  Sample section : 0xC440 -> 0xC43D
  File size      : 8292462 -> 8292459 bytes
```

## Building

`tools/ecwconvert.c` is built with the rest of the toolkit (CMake or `make`). It is also a
single ANSI C89 file with no dependencies, independent of `lib/`, so it builds alone with any C
compiler, including 16-bit DOS compilers. The file is streamed rather than loaded into memory, and byte order
is handled explicitly, so it works on big-endian hosts too.

| Platform | Command |
|---|---|
| Linux, macOS, BSD | `cc -O2 -o ecwconvert tools/ecwconvert.c` |
| Windows (MSVC) | `cl /O2 tools\ecwconvert.c` |
| Windows (MinGW) | `gcc -O2 -o ecwconvert.exe tools/ecwconvert.c` |
| DOS (Open Watcom) | `wcl -ox tools\ecwconvert.c` |

## File format notes

All values are little-endian.

| Offset | Content |
|---|---|
| `0x00` | `ECLW` signature |
| `0x08` | u32: directory offset (`0x700` in known banks) |
| `0x10` | Copyright text |
| `0x60` | Description text |
| `0xB0` | Internal file name |
| directory | Groups of (offset, size, ...) entries. The second u32 is the offset of the first section, which follows the directory directly. The directory's last entry, 8 bytes before that first section, is the sample section's (offset, size). |
| sample section | Starts with u32 `0x10` and u32 size, and runs to the end of the file |

ECWConvert checks all of these before writing anything. To find the filler, it looks for
the directory entry that ends 0–3 bytes before the sample section, and it rejects files
where the bytes in between are not `0xEE`.
