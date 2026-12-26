# ecwmidi: Windows MIDI driver

A user-mode WinMM MIDI output driver. Programs that play MIDI through Windows (media players,
games, sequencers) see a MIDI output device named **ECW Synth (AudioPCI)** and hear the AudioPCI
synth with any `.ECW` bank.

| File | |
|---|---|
| `ecwmidi.c` | The driver: `DriverProc`, `modMessage`, the synth and its audio thread. |
| `wasapi_out.c` | Audio output through WASAPI shared mode (Windows Vista and later). |
| `../../tools/audio_winmm.c` | Fallback output through `waveOut`, for older Windows. |
| `ecwmidicfg.c` | Installer and settings tool, command line. |
| `ecwmidicfg-gui.c`, `.rc`, `.manifest`, `.ico` | The same as a dialog. |
| `make_icon.py` | Draws `ecwmidicfg-gui.ico` (Python, standard library only). |
| `cfgcore.c` | The installing and settings code both tools share. |
| `ecwmidi.def` | Exports (`DriverProc`, `modMessage`). |

## How it works

- WinMM loads `ecwmidi.dll` into each program that opens the device. The first open in a
  program loads the bank and starts an audio thread; the last close stops it. Several handles
  in one program share one synth.
- Incoming messages go into a queue. Before each 256-frame block (11.6 ms) the
  audio thread applies the queued messages, renders the block at 22,050 Hz and writes it to the
  sound device. That is the AudioPCI driver's own timing. Total delay is the output latency
  (default 80 ms) plus up to one block.
- WASAPI converts 22,050 Hz to the device's rate. If WASAPI is not available, it uses `waveOut`.
- Long messages (`midiOutLongMsg`) are read as a stream of MIDI bytes, not only as system
  exclusive: the MCI sequencer, which Windows Media Player uses for `.mid` files, sends most of
  a song's notes and controllers that way. Running status works in long and short messages.
- System exclusive: GM System On, GS Reset and XG System On reset the synth; other messages
  are accepted and ignored. `midiOutReset` releases all notes. `midiOutSetVolume` scales the
  output.
- Settings apply while the device is open: the audio thread watches both settings keys. Reverb
  and chorus change at once; a new bank replaces the synth (notes that are sounding stop); a new
  latency reopens the sound output. A bank that cannot be loaded is ignored and the old one keeps
  playing. Windows can only watch a key that exists, so the driver creates the (empty) per-user
  settings key when it first opens.
- The C runtime is linked statically, so no Visual C++ redistributable is needed.

## Settings dialog

`ecwmidicfg-gui.exe` does everything `ecwmidicfg` does, in a window:

- **Wavetable bank:** the bank in use, where the setting comes from (yours, all users, or the
  default), and what is in it. The folder icon opens the bank's folder in Explorer with the
  bank selected. *Browse...* chooses your own bank; *Copy for All Users...* copies one and sets
  it for everybody; the third button removes your own setting.
- **Effects and output:** reverb, chorus and latency. They are saved as soon as they change.
- **Driver:** whether it is installed, *Install*/*Reinstall*, *Uninstall...* and *Test*.
- **Reset to Defaults** removes your own settings (bank, reverb, chorus, latency), after asking.
  The bank set for all users stays. `ecwmidicfg reset` does the same.

It runs as the user. The buttons with the shield (install, uninstall, copying a bank for all
users) start it again with administrator rights for just that action, after the usual Windows
prompt. Put it in the same folder as the DLLs, like `ecwmidicfg.exe`.

## Install

Build both architectures (see below), put `ecwmidi_x64.dll`, `ecwmidi_x86.dll`,
`ecwmidicfg.exe` and `ecwmidicfg-gui.exe` in one folder. Then choose *Install* in the dialog, or
in a command prompt **run as administrator**:

```
ecwmidicfg install
```

It copies each DLL as `ecwmidi.dll` into `System32` (64-bit programs) and `SysWOW64` (32-bit
programs), and registers it under
`HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Drivers32` as the first free `midi`..`midi9`
entry, in both registry views. On 32-bit Windows only `ecwmidi_x86.dll` is needed. Remove it
with `ecwmidicfg uninstall`, which also deletes the copied banks and the settings.

Then choose the bank:

```
ecwmidicfg bank F:\path\to\EAPCI8M.ECW          your bank, used where it is (no administrator rights)
ecwmidicfg bank /copy F:\path\to\EAPCI8M.ECW    copy it and use it for all users (administrator)
```

Both check the file before saving anything. A plain `bank` stores the file's path for you only:
the file must stay where it is. `bank /copy` copies it to
`%ProgramData%\Xlfdll\ECWToolkit\Banks` (clearing a read-only attribute, as on files from a CD),
and makes the copy the bank for every user who has not chosen their own. Your own `bank` setting
is removed at the same time, so the copy applies to you too.

Other settings, per user:

```
ecwmidicfg reverb 2
ecwmidicfg chorus 1
ecwmidicfg latency 80
ecwmidicfg reset                          remove your settings (the all-users bank stays)
ecwmidicfg show                           which bank applies, and why
ecwmidicfg test                           plays a scale through the driver
```

| Key | Values |
|---|---|
| `HKEY_CURRENT_USER\Software\Xlfdll\ECWMidi` | Your settings: `Bank`, `Reverb`, `Chorus`, `Latency`. |
| `HKEY_LOCAL_MACHINE\Software\Xlfdll\ECWMidi` | All users: `Bank` from `bank /copy`. Used for any value missing from yours. |

Settings take effect at once, also in programs that are already playing. Without any `Bank` setting the
driver uses `%SystemRoot%\System32\drivers\EAPCI2M.ECW`, where Creative's driver installs it;
32-bit programs find it there too, despite Windows redirecting their `System32` to `SysWOW64`.
If the bank cannot be loaded, opening the device fails with `MMSYSERR_ERROR`.

Choosing the device: most programs let you pick a MIDI output device. Programs that always use
the default device get Microsoft GS Wavetable Synth on Windows 8 and later, which have no
setting for the default; a MIDI mapper utility can redirect them.

## Build

CMake builds it on Windows along with the tools (`cmake -B build -A x64`, then again with
`-A Win32` for the 32-bit DLL). With the MSVC command line, from this folder, in a matching
Developer Command Prompt:

```
cl /O2 /MT /LD /I..\..\lib\include /I..\..\tools ecwmidi.c wasapi_out.c ..\..\tools\audio_winmm.c
   ..\..\lib\src\*.c ole32.lib winmm.lib advapi32.lib /Fe:ecwmidi_x64.dll /link /DEF:ecwmidi.def
cl /O2 /MT /I..\..\lib\include /I..\..\tools ecwmidicfg.c cfgcore.c ..\..\lib\src\*.c winmm.lib advapi32.lib shell32.lib
rc ecwmidicfg-gui.rc
cl /O2 /MT /I..\..\lib\include /I..\..\tools ecwmidicfg-gui.c cfgcore.c ..\..\lib\src\*.c ecwmidicfg-gui.res
   winmm.lib advapi32.lib shell32.lib comctl32.lib comdlg32.lib user32.lib ole32.lib /link /SUBSYSTEM:WINDOWS /MANIFEST:NO
```

(`ecwmidi_x86.dll` from an x86 prompt.)

## Testing without installing

Set `ECWMIDI_BANK` to a bank path and load the DLL directly: call `DriverProc` with
`DRV_LOAD`, then `modMessage` with `MODM_OPEN`, `MODM_DATA` and `MODM_CLOSE`. That is how it
was tested: both builds pass every message above, play MIDI files in real time with the 2 MB and
8 MB banks, fail cleanly on a missing or invalid bank, and apply reverb, latency and bank changes
while open. Installed, it plays through WinMM in real programs, including Windows Media Player
(which sends most notes in long messages through the MCI sequencer).
