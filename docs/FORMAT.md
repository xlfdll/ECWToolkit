# ECW wavetable bank format

The ECW format holds Ensoniq / Creative AudioPCI MIDI wavetable banks (ES1370, ES1371, ES1373).
Creative never published it. This document combines:

- John N. Engelmann's reverse-engineered specification, version 1.5 (2009), shipped with the
  public-domain [ecw2sfz](https://sourceforge.net/projects/ecw2sfz/) project ("the spec");
- checks against the 2, 4 and 8 MB banks (`2mg4.ecw`, `EAPCI2M.ECW`, `EAPCI4M.ECW`, `EAPCI8M.ECW`);
- the AudioPCI drivers: the NT 4.0 Alpha driver `eapci40.sys`, which still has debug symbols, and
  the x86 WDM driver `sbpci.sys` 5.12.01.5017.

Status labels: **verified** (confirmed by driver code and/or data), **consistent** (agrees with all
bank data, but not yet confirmed in driver code), **spec** (from the spec only, not yet checked).
How the synth uses the bank is in [SYNTH.md](SYNTH.md).

All values are little-endian.

## File layout

| Offset | Size | Content | Status |
|---|---|---|---|
| `0x000` | 4 | `ECLW` signature | verified (both drivers check it) |
| `0x008` | 4 | Offset of the table directory, `0x700` | verified |
| `0x00C` | 4 | Always 16, unused | spec |
| `0x010` | 80 | Copyright text | verified |
| `0x060` | 80 | Waveset name, shown in the control panel | verified |
| `0x0B0` | 256 | Internal file name (not used) | verified |
| `0x1B0` | 80 | Description | spec |
| `0x200` | 1280 | Information text | spec |
| `0x700` | 4 | `01 00 01 00` | verified |
| `0x704` | 6 × 12 | Tables: offset, size, count (see below) | verified |
| `0x74C` | 4 | `01 00 01 00` | verified |
| `0x750` | 4 × 12 | Arrays: offset, size, count | verified |
| `0x780` | 4 | `01 00 01 00` | verified |
| `0x784` | 8 | Sample section: offset, size | verified |
| `0x78C` | | Tables, in directory order, back to back | verified |
| | 0–3 | `0xEE` filler (v3 layout only) | verified |
| sample section | to end of file | Sample data | verified |

### Tables

| # | Table | Record size | Alpha driver name |
|---|---|---|---|
| 1 | Bank map | 256 (128 × u16), count 1 | `programmap_map` |
| 2 | Drum kit map | 256, count 1 | `drummap_map` |
| 3 | Program maps | 256 each | `program_map_array` |
| 4 | Drum maps | 256 each | `drummap_array` |
| 5 | Instruments | 23 | `program_array` |
| 6 | Patches | 76 | `ws_array` |
| 7 | Array #1 | 2 | `category_array` |
| 8 | Array #2 | 2 | `checksum_array` |
| 9 | Array #3 | 2 | `wave_desc_index_array` |
| 10 | Sample headers | 16 | `wave_descriptor_array` |

Every table's size equals count × record size in all known banks (verified). `ECW_NONE`
(`0xFFFF`) marks unused map and array entries.

| Bank | Program maps | Drum maps | Instruments | Patches | Sample headers |
|---|---|---|---|---|---|
| 2 MB v2/v3 | 2 | 2 | 199 | 229 | 237 |
| 4 MB v4 | 14 | 8 | 287 | 301 | 356 |
| 8 MB v5 | 14 | 9 | 319 | 332 | 446 |

## MIDI mapping (verified by data)

- **Bank map:** MIDI bank number → program map index. The 2 MB bank maps bank 0 → 0 and
  bank 127 → 1; the larger banks add GS variation banks.
- **Drum kit map:** drum kit (program on the drum channel) → drum map index.
- **Program map:** program → instrument index.
- **Drum map:** note → instrument index.

## Instruments (23 bytes) (verified: `EGS_get_program`, `EGS_key_down`)

Byte 0 selects the type.

**Type 2, sample instrument:**

| Offset | Content |
|---|---|
| 1 | Sub-type: 0 mono, 1 stereo (both layers), 2 key split, 3 velocity split; others play nothing |
| 2 | Split point: layer 1 for key (sub-type 2) or velocity (sub-type 3) ≤ this value, else layer 2 |
| 3 | Layer 1 (10 bytes) |
| 13 | Layer 2 (10 bytes) |

Layer (10 bytes): u16 patch index, s8 amplitude, s8 pan, s8 coarse tune (semitones), s8 fine tune
(1/256 semitone), big-endian u16 delay (counted down by 11 per 256-frame block, about 1 per millisecond), 1 unused byte, u8 exclusive group (low 3 bits;
drum channels cut the previous note of the same group, for example open and closed hi-hat).

The specification's "sub-type 3 = mono, layer in slot 2" is wrong: it is a velocity split.

**Type 255, regions:** byte 1 = 0 compares the key, non-zero compares the velocity. 7 entries of
(u16 instrument, u8 maximum) from byte 2; the first entry whose maximum ≥ the value wins. The
driver resolves one level only. Example: 2 MB program 1 (Bright Piano) has key regions ≤36, ≤59
and ≤127.

## Patches (76 bytes)

| Offset | Content | Status |
|---|---|---|
| `0x00` | s8 pitch envelope depth: `pitch += env * depth >> 8` | verified |
| `0x01` | s8 LFO pitch depth: `pitch += lfo * depth >> 10` | verified |
| `0x02` | Key scaling: 0 = 12 keys/octave, 1 = fixed at note 60, 2 = 24 keys/octave around 60 | verified |
| `0x0B` | u16 sample category (array #1 index) | verified |
| `0x0D` | u16 checksum of the preferred sample alternative (0 means 1) | verified |
| `0x10` | s8 split adjust: subtracted from the note that picks the sample header | verified |
| `0x1B` | Pitch envelope (14 bytes) | verified (location) |
| `0x2A` | Wave envelope (14 bytes), used for transwave samples | verified (location) |
| `0x39` | Amplitude envelope (14 bytes) | verified (location) |
| `0x48` | LFO parameters | verified (location) |

Patch bytes `0x03`–`0x05` are amplitude key scaling (verified): s8 slope (1/12 dB per key), center
key, and mode (1 = keys below the center get quieter by slope per key, 2 = keys above, else off).
Patch `0x48`–`0x4B` is the LFO (verified): depth, rate (table index), fade-in time (envelope time
index), start phase (1/128 cycle).

**Envelope (14 bytes)** (verified: `env_start_attack`, `env_next_stage`, `env_go_into_release`):

| Byte | Content |
|---|---|
| 0 | s8 velocity → release time |
| 1, 2 | segment 1 time and level (the envelope starts at level 0) |
| 3, 4 | segment 2 time and level |
| 5, 6 | segment 3 time and level |
| 7, 8 | segment 4 time and level; level 8 is the sustain level |
| 9 | release time |
| 10 | velocity → level (0 = none, 127 = full) |
| 11 | velocity → segment 1 time |
| 12 | s8 key → time (keys above 66 shorten segments 2–4 when positive) |
| 13 | mode: 0 sustain until note-off, 1 release after segment 4 (note-off ignored), 2 loop |

Times index the driver's envelope time table (0–100, in 256-frame blocks); levels are 0–127.
SYNTH.md has the arithmetic. The specification's names (release destination, attack delay,
initial level, ...) do not match what the driver does.

The specification's "`0x0D` detune" is wrong: it is the checksum.

## Sample lookup (verified: `get_wave_ptr`)

Array #1 maps a category to the first of its **alternatives**. Arrays #2 and #3 are parallel: for
each alternative, a checksum and a sample header index. A category's alternatives run until a
zero checksum. The driver uses the alternative whose checksum equals the patch's `0x0D`, or else
the category's first alternative. An empty category (`0xFFFF`) uses alternative 0. A category
above 400 counts as 0.

From that sample header, consecutive headers form a keyboard split: the driver uses the first
header whose highest note ≥ the note (key and layer tune, minus the patch's split adjust; out of
0–127 means 60). Example: the 2 MB piano uses headers 165–172 (≤33, ≤38, ≤53, ≤63, ≤70, ≤77, ≤87,
≤127).

## Sample headers (16 bytes)

| Offset | Content | Status |
|---|---|---|
| 0 | Highest note for this header | verified |
| 1 | Flags: `& 7` selects the loop mode (2–5 loop, others play once); `0x80` = transwave | verified |
| 2 | s16 tune in 1/256 semitone (byte 3 = signed coarse, byte 2 = fine) | verified |
| 4 | u32 start | verified |
| 8 | u32 loop start | verified |
| 12 | u32 end (also loop end) | verified |

Positions are **bit offsets** from the start of the sample section: byte offset × 8, so frame
index = value / 16. All known values are multiples of 16. The specification's "coarse = byte −
128" is wrong.

## Sample section

| Offset | Content |
|---|---|
| 0 | u32 `0x10` |
| 4 | u32 section size |
| 8 | Info area: `RDNS` tag, sample-set names (22-byte entries with a 12-character name), a copy of the sample headers. Not needed for playback |
| … | Audio |

Audio is **16-bit signed little-endian mono PCM** (verified: read at the header offsets, the
data is smooth audio; shifted by one byte, it is noise).

### Alignment and the Alpha driver

The Alpha driver reads the bank into memory starting 1 byte past its buffer
(`softsyn_load_waveset`: `addl v0, #1, s1`). Combined with the v2 layout's odd sample-section
offset (`0x7879`), this puts every 16-bit sample on an even address. v3 banks moved the sample
section to a 4-byte boundary for drivers that read the bank as is.

### Split banks (x86 driver only)

The x86 loader (`sbpci.sys`, function at `0x311A8`) also accepts a file that starts with `CHUK`
instead of `ECLW`. It then reads follow-on files whose names end in `01`, `02`, and so on. No such
bank is known; ECWToolkit does not support them yet.

## Open questions

1. Patch bytes `0x06`–`0x0A`, `0x0F` and `0x11`–`0x1A`: not read by the sample synth (some may
   belong to the FM voice mode).
2. Reverb and chorus parameters, if the bank holds any.

See [SYNTH.md](SYNTH.md) for the work list.
