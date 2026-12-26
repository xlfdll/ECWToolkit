# ECW MIDI driver for older Windows NT

This is a separate build of the ECW MIDI driver for **Windows NT 3.1, 3.5,
3.51, 4.0, 2000 and XP** (x86). It does the same job as the driver in
`drivers/windows` and looks the same to programs and users: it installs as
`ecwmidi.dll`, shows the device "ECW Synth (AudioPCI)" and uses the same
settings key, `Software\Xlfdll\ECWMidi`. Only the code is
separate.

| | Current driver | Legacy driver |
|---|---|---|
| Source | `drivers/windows` | `drivers/windows-legacy` (`ecwlmidi.c`) |
| Settings tool | `ecwmidicfg`, `ecwmidicfg-gui` | `ecwlmidicfg` (command line) |
| Windows | Vista (probably) or 7 SP1 and later | NT 3.1 to XP |
| Architectures | x86, x64, ARM64 | x86 only |
| Sound output | WASAPI, or waveOut | waveOut |

**Status: built, not yet tested on the old systems.** On Windows 11 (where it
won't install), loading the DLL directly works: it reports the device, plays a MIDI file and rejects
a file that isn't an ECW bank.

## How it is built for NT 3.1

Current Visual C++ can't target anything before Vista through its own C
runtime, so this build doesn't use one:

- `minicrt.c` provides the few C functions the synth library needs: memory
  (on `HeapAlloc`), `memcpy` and friends, `floor`, `pow` and `lrint` on the
  x87 FPU, the compiler's float-to-integer and stack-probe helpers, and a
  small `vsnprintf` for the library's error messages. The library's `fopen`
  path is stubbed: banks are read with `CreateFile`.
- The x87 `pow`, `floor` and `lrint` were checked against Microsoft's: all
  1,536 pitch table entries come out the same, and `lrint` agrees across the
  synth's whole output range, so the synth's output is unchanged.
- Code is compiled with `/arch:IA32` (no SSE), so it runs on any 386 or
  later with an FPU. The disassembly has no MMX, SSE or Pentium Pro
  (`cmov`, `fcomi`) instructions.
- Every Windows function both files import exists in Windows NT 3.1.
  `DriverCallback` is looked up at run time, and done by the driver itself if
  `winmm.dll` doesn't have it.
- Modern linkers won't write a Windows version below 5.01 into the file, so
  `setpever.c` patches both files afterward: operating system and subsystem
  version 3.10, no DLL characteristics flags, and no debug directory.

## Differences from the current driver

- **waveOut only**, at 22,050 Hz stereo, four buffers. If there's no wave
  mapper (Windows NT 3.1 may not have one), it tries each wave device in turn.
  Without any device, it keeps consuming MIDI and tries again every second.
- **Default latency is 150 ms** (40–1000), because older systems' waveOut
  needs more buffering.
- **Settings are checked about once a second** instead of being watched, so
  changes still apply while music plays.
- **A bank copied for all users** goes to
  `%SystemRoot%\System32\Xlfdll\ECWToolkit\Banks`, since these systems have no
  ProgramData folder.
- **Registration** is written through the `[drivers32]` section of
  `system.ini`. Windows NT maps that to
  `HKLM\Software\Microsoft\Windows NT\CurrentVersion\Drivers32`, so the same
  call works on every version.
- `ecwlmidicfg install` refuses to run on Windows Vista and later, so it can't
  replace the current driver there.
- There is no GUI and no administrator prompt (UAC doesn't exist on these
  systems): `install`, `uninstall` and `bank /copy` need an administrator
  account.

The MIDI handling is the same: long messages are read as MIDI byte streams
with running status, GM/GS/XG reset SysEx resets the synth, and the device
volume applies.

## ecwlmidicfg

```
ecwlmidicfg install               copy ecwmidi.dll to the system directory and register it
ecwlmidicfg uninstall             remove the driver, its settings and copied banks
ecwlmidicfg show                  the driver's state and the settings in use
ecwlmidicfg test                  play a scale through the driver
ecwlmidicfg bank PATH             use this .ECW bank (for you)
ecwlmidicfg bank /copy PATH       copy the bank to the system directory, for all users
ecwlmidicfg reverb 0-3            synth reverb (0 = off)
ecwlmidicfg chorus 0-3            synth chorus (0 = off)
ecwlmidicfg latency 40-1000       output buffering in milliseconds (default 150)
ecwlmidicfg reset                 remove your settings (the all-users bank stays)
```

`install` copies `ecwmidi.dll` from the folder `ecwlmidicfg.exe` is in. Without
a bank setting, the driver uses `%SystemRoot%\System32\drivers\EAPCI2M.ECW`,
where Creative's driver puts its bank.

On 64-bit Windows XP, the driver works only for 32-bit programs.

## Building

From an x86 Visual C++ command prompt (`vcvars32.bat`):

```
drivers\windows-legacy\build.cmd [OUTPUT_DIR]      (default build\legacy)
```

It writes `ecwmidi.dll` and `ecwlmidicfg.exe` into `build\legacy`, apart
from the current driver's build. This build is separate from
CMake, because it needs its own compiler and linker options throughout.

## Files

| File | |
|---|---|
| `ecwlmidi.c`, `ecwlmidi.def` | The driver. |
| `ecwlmidicfg.c` | The settings tool. |
| `minicrt.c` | The C runtime replacement. |
| `setpever.c` | Patches the Windows version in the built files. |
| `build.cmd` | The build. |
