# ECWToolkit design

The goal is to play MIDI through ECW banks without AudioPCI hardware: first as a MIDI-to-WAV
renderer, then as a MIDI soft driver.

The AudioPCI chips have no wavetable hardware. The whole synthesizer runs in the driver
(`softsyn_*`, envelopes, LFOs, reverb), which mixes voices into PCM and plays them through one of
the chip's DACs. So the sound can be reproduced exactly in portable code.

## Layers

```
 ecw     bank reader                          lib/src/ecw.c                  done
 voice   note-on: layers, sample, pitch       lib/src/ecw_voice.c            done
 synth   MIDI, envelopes, LFO, mixer, effects lib/src/ecw_synth.c, ecw_fx.c  done
 tools   ecwtool, ecwrender (MIDI -> WAV),    tools/                         done
         ecwplay (real time), ecwconvert
         shared: smf.c (MIDI files), audio_*.c (output), midiin_*.c (input)
 drivers Windows WinMM driver                 drivers/windows/               written
         Linux, macOS                         drivers/                       later
```

- **C99, no dependencies, no global state.** Every object is created and freed explicitly, so
  several synths can run at once (a driver may be opened by more than one program).
- **No I/O in the synth.** It renders into a caller's buffer: `ecw_synth_render(synth, int16_t
  *out, frames)`. File loading stays in `ecw.c`, audio output in the drivers.
- **Driver timing.** A MIDI message takes effect at the start of the next 256-frame block, as in
  the driver. `ecwrender` and `ecwplay` both send each event at its exact frame, and give the
  same samples.
- **Fixed-point where the driver uses fixed point**, so the output can match the original
  bit for bit where practical.

## Reference for the synth

`sbpci.sys` 5.12.01.5017 (x86), mapped with the symbols of the NT 4.0 Alpha driver, which shares
its synth code. Findings, addresses and the work list are in [SYNTH.md](SYNTH.md).

Each step gets a test: render the same notes with `ecwrender` and in the ES40 Alpha VM (or a
Windows 98 VM with an emulated AudioPCI, if one is available), and compare the recordings.

## Drivers

- **Windows:** a user-mode WinMM MIDI driver, like VirtualMIDISynth and OmniMIDI: a DLL that
  exports `modMessage` and plays through WASAPI. Needs 32- and 64-bit builds and registration
  under `Drivers32`. Windows MIDI Services (Windows 11) is an alternative.
- **Linux:** an ALSA sequencer client. **macOS:** a CoreMIDI virtual destination.
- **Embedded:** the 2 MB bank fits in PSRAM on boards like the M5Stack Fire.

## Not supported yet

- Split (`CHUK`) banks: the x86 loader accepts them, but no example exists.
