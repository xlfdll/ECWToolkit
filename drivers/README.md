# Drivers

MIDI drivers that play through the ECW synth in [../lib](../lib).

- [windows/](windows/): **ecwmidi**, a WinMM MIDI output driver with an installer. Written;
  installation not yet tested.

| Host | Approach |
|---|---|
| Windows | User-mode WinMM MIDI driver: a DLL exporting `modMessage`, audio through WASAPI, 32- and 64-bit builds registered under `Drivers32` (done, `windows/`). Windows MIDI Services (Windows 11) is an alternative. |
| Linux | ALSA sequencer client. |
| macOS | CoreMIDI virtual destination. |

The synth is complete (see [../docs/SYNTH.md](../docs/SYNTH.md)). The real-time player
[`ecwplay`](../tools/ecwplay.c) already does what a driver does, except for being a driver: it
feeds live MIDI to the synth and streams the output to the sound device. Its audio and MIDI
input modules (`tools/audio_*.c`, `tools/midiin_*.c`) show the timing and buffering a driver
needs. See [../docs/DESIGN.md](../docs/DESIGN.md) for the overall plan.
