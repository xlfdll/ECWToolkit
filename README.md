# ECWToolkit

Software playback of Ensoniq / Creative AudioPCI MIDI wavetable banks (`.ECW`), with the goal of
MIDI drivers that sound like the original AudioPCI synth on any machine.

The AudioPCI chips have no wavetable hardware: the synth runs inside the driver. ECWToolkit
reproduces it from the drivers' own code. The reference is the last x86 driver,
`sbpci.sys` 5.12.01.5017; the NT 4.0 Alpha driver, which shares the synth code and still has its
debug symbols, serves as the map.

## State

| Part | State |
|---|---|
| Bank reader (`lib/include/ecw.h`) | Done. Fields confirmed against driver code. |
| Note-on: instrument, layers, sample, pitch (`lib/include/ecw_voice.h`) | Done. Matches the driver; tuning checked. |
| Synth (`lib/include/ecw_synth.h`) | Done. The output is identical to the driver's, bit for bit, from MIDI messages to the stereo output with reverb and chorus, checked by running the driver's code in an emulator. |
| MIDI renderer (`ecwrender`) | Done. |
| Real-time player (`ecwplay`) | Done on Windows: MIDI files and live MIDI input. The Linux code (ALSA output, raw MIDI device input) is written but not yet compiled or tested. |
| Remaining check | A recording from the real driver. See [docs/SYNTH.md](docs/SYNTH.md). |
| Windows MIDI driver ([drivers/windows](drivers/windows)) | Done: installs, plays in real programs (Windows Media Player included), settings apply while playing. Settings tool as command line (`ecwmidicfg`) and dialog (`ecwmidicfg-gui`). Built for x86, x64 and ARM64 (ARM64 untested). |
| Legacy MIDI driver ([drivers/windows-legacy](drivers/windows-legacy)) | Built for Windows NT 3.1 to XP (x86), separate from the current driver; not yet tested on those systems. |
| Linux and macOS drivers | Later. See [docs/DESIGN.md](docs/DESIGN.md). |

## Layout

| Folder | Content |
|---|---|
| `lib/` | The ECW library: bank reader and synth (C99) |
| `tools/` | `ecwtool` (inspect banks, export samples), `ecwrender` (MIDI file to WAV), `ecwplay` (real-time player) and `ecwconvert` (v2/v3 layout converter) |
| `drivers/` | MIDI drivers built on the library: `windows/` (WinMM driver, and its settings tools `ecwmidicfg` and `ecwmidicfg-gui`) |
| `docs/` | File format, synth notes, driver notes, design |
| `re/` | Reverse-engineering scripts, and `re/verify`: checks against the driver's code in an emulator |

Documentation: [docs/FORMAT.md](docs/FORMAT.md) (file format), [docs/SYNTH.md](docs/SYNTH.md)
(synth, with driver addresses), [docs/DRIVER.md](docs/DRIVER.md) (the rest of the driver: chip,
audio path, bank loading, control interface), [re/](re/) (reverse-engineering tools).

## Library

```c
#include "ecw.h"
#include "ecw_voice.h"

ecw_bank *bank;
char err[256];
if (ecw_open_file("EAPCI2M.ECW", &bank, err, sizeof(err)) != ECW_OK) { /* err says why */ }

/* What a note-on starts: bank 0, program 0, key 60, velocity 100 */
ecw_voice_setup v[2];
unsigned n = ecw_note_on(bank, 0, 0, 0, 60, 100, v);
for (unsigned i = 0; i < n; i++) {
    ecw_sample s;
    ecw_get_sample(bank, v[i].sample, &s);
    const int16_t *pcm = ecw_frames(bank) + s.start;   /* s.end - s.start frames */
    /* play pcm at v[i].increment (16.16 frames per output frame) at ECW_OUTPUT_RATE */
}

ecw_close(bank);
```

- Reads v2 and v3 layouts and all known 2, 4 and 8 MB banks.
- Checks every table before use: a bad file gives an error, never an out-of-range read.
- Samples are converted to aligned, host-order `int16_t`, so it works on any CPU.
- Every record also exposes its raw bytes.

## ecwtool

```
ecwtool info FILE                 Header and table summary
ecwtool programs FILE             Melodic program maps
ecwtool drums FILE                Drum kit maps
ecwtool instrument FILE INDEX     One instrument with its patches and samples
ecwtool samples FILE              All sample headers
ecwtool note FILE BANK PROGRAM KEY [VELOCITY [drum]]
                                  Voices a note-on starts, with sample and pitch
ecwtool export FILE DIR [RATE]    Write every sample header as DIR/sNNN.wav
```

Exported WAV files include their loop points (`smpl` chunk).

## ecwrender

```
ecwrender [-r REVERB] [-c CHORUS] [-t TAIL] BANK.ECW INPUT.MID OUTPUT.WAV
```

Renders a Standard MIDI File (format 0 or 1) to 22050 Hz 16-bit stereo, the synth's native
output. `-r 1`–`3` turns on the driver's reverb (input level), `-c 1`–`3` its chorus; both are off
by default. `-t` sets how long to render after the last event (default 2 seconds).

## ecwplay

```
ecwplay [options] BANK.ECW [FILE.MID ...]
```

Plays MIDI files in turn through the sound device, in real time. With `-i`, it also plays live
MIDI input, and with `-i` and no files it plays live input until Ctrl+C.

| Option | |
|---|---|
| `-r 0-3`, `-c 0-3` | Reverb and chorus, as in `ecwrender`. |
| `-d DEV` | Audio output device. |
| `-l MS` | Output latency (default 100 ms). Live input is also delayed by up to one 256-frame block (11.6 ms), as in the driver. |
| `-i DEV` | Live MIDI input. |
| `-o -` | Write raw PCM to standard output instead (22050 Hz, 16-bit little-endian stereo). |
| `-t SEC` | Play this long after each file ends (default 1). |
| `-q` | No status line. |
| `-L` | List the devices. |

| Platform | Audio output (`-d`) | MIDI input (`-i`) |
|---|---|---|
| Windows | WinMM `waveOut`, by number; works on every Windows NT version | WinMM MIDI input port, by number |
| Linux | ALSA, by name (`default`, `hw:0,0`) | Raw MIDI device such as `/dev/snd/midiC1D0` |
| Others | None: use `-o -`, for example `ecwplay -o - bank.ecw song.mid \| play -t raw -r 22050 -e signed -b 16 -c 2 -` | Raw MIDI device or FIFO |

The sound is exactly `ecwrender`'s: `ecwplay -o -` gives the same samples.

## ecwconvert

Converts banks between the v2 layout (Ensoniq, 1997) and the v3 layout (Creative, 1999). The
NT 4.0 Alpha driver needs v2; later drivers load v3. See [docs/ECWCONVERT.md](docs/ECWCONVERT.md).

```
ecwconvert info FILE...              Show a bank's header and layout
ecwconvert v2 [-f] INPUT OUTPUT      Convert to the v2 layout
ecwconvert v3 [-f] INPUT OUTPUT      Convert to the v3 layout
```

## Building

C99; the only dependency is the C math library. `ecwplay` also uses WinMM on Windows and ALSA
on Linux (optional).

| Platform | Command |
|---|---|
| Any (CMake) | `cmake -B build && cmake --build build` |
| Linux, macOS, BSD | `make`; for ALSA output in `ecwplay`: `make PLAY_AUDIO=tools/audio_alsa.c PLAY_LIBS=-lasound` |
| Windows (MSVC) | See the comments at the top of the Makefile. |

## Credits

The first description of the format came from John N. Engelmann's ECW specification (1.5, 2009),
shipped with the public-domain [ecw2sfz](https://sourceforge.net/projects/ecw2sfz/) project.
Several of its fields turned out to be different in the driver code; see docs/FORMAT.md.

The repository holds no wavetable banks or driver binaries: they are Creative's copyrighted files.
