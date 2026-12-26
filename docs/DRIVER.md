# AudioPCI WDM driver (`sbpci.sys`): everything outside the synth

[SYNTH.md](SYNTH.md) covers the software synth. This document covers the rest of the driver:
how it starts, how it talks to the chip, how audio reaches the DAC, how the `.ECW` bank is
chosen and loaded, and its private control interface.

Subject: `sbpci.sys` 5.12.01.5017 (Creative, June 2002), from
`Creative Sound Blaster AudioPCI Series Drivers Upgrade 5.12.01.5017\Drivers\Wdmdrv`. It is
x86 code with no symbols. Addresses are virtual addresses (image base `0x10000`). The PDB path left
in the binary is `D:\dev2\bdm\clm\drivers\1371-5880\wdm\full\bin\i386\sbpci.pdb`.

How each statement was established:

| Mark | Meaning |
|---|---|
| (code) | Read in the disassembly. |
| (INF) | From `ctpci2K.inf`. |
| (public) | Register names and bit meanings from public ES1371/ES1373/CT5880 documentation (for example the Linux and ALSA drivers), matched against what the code does. |
| (inferred) | Consistent with the code but not traced to the end. |

Unmarked statements in a section follow that section's mark.

## Package

| File | Role (INF) |
|---|---|
| `sbpci.sys` | The WDM driver. |
| `ctpci2K.inf` | Installs it (`DriverVer 06/11/2002,5.12.01.5017`). |
| `EAPCI2M.ECW` | Default MIDI bank, copied to `%SystemRoot%\system32\drivers`. |
| `sbemul.sys` | Listed next to `sbpci.sys` in `NTMPDriver`; not examined. |
| `a3d.dll` | A3D emulation COM object. |
| `sbres32.dll`, `sbres16.dll`, `CTSETRes.Dll`, `CTPCIR32.DLL` | Property pages and resources. |
| `sbIoctl.exe`, `ctsetup.exe`, `ensdef.exe` | Utilities; `sbIoctl.exe` presumably uses the control device below (inferred). |

## Supported hardware

From the INF: PCI vendor `1274` (Ensoniq), devices **`1371`** (ES1371/ES1373) and **`5880`**
(CT5880), with many subsystem IDs (Creative CT4750, CT4751, CT4740, CT4815, an audio/modem
combination card, and Asus, Gigabyte, MSI and AOpen boards). There is **no `5000`**: the ES1370 is
not supported. That chip needs the older driver, such as the NT 4.0 Alpha `eapci40.sys`.

The code tells chip generations apart by device ID and revision (code, `0x16758`, `0x16A70`):

| Test | Meaning (public) | Used for |
|---|---|---|
| device `5880` | CT5880 | All late-chip features. |
| device `1371`, revision 7, or revision ≥ 9 | ES1373 / later ES1371 steppings | Same late-chip setup as the CT5880. |
| device `1371`, revision ≥ 4, or `5880` | | A DPC and timer for the extra interrupt source (see [Interrupts](#interrupts)). |
| device `5880` with revision ≥ 4 | | A per-chip constant of 6 instead of 8 (purpose not identified). |

The driver also reads `HKLM\SOFTWARE\Creative Tech\Installation\CardInfo\` values `SVID`, `SDID`,
`AC97` and `Gameport` (code, `0x142B4`), written by the installer.

## Driver structure

A standard PortCls audio adapter driver (code):

- **`DriverEntry`** (`0x10DA3`):
  - Calls `PcInitializeAdapterDriver` with `AddDevice` = `0x10D76`.
  - Records the WDM level in a global: `IoIsWdmVersionAvailable` 1.32 → 4, 1.16 → 3, 1.05 → 2, 1.00 → 1. Some later code depends on it, for example a DirectSound check skipped at level 4.
  - Replaces five IRP handlers in the driver object and forwards anything not for itself to PortCls:
    - `IRP_MJ_CREATE` and `IRP_MJ_CLOSE` → `0x18032`
    - `IRP_MJ_DEVICE_CONTROL` → `0x1807E`
    - `IRP_MJ_INTERNAL_DEVICE_CONTROL` → `0x180CE`
    - `IRP_MJ_POWER` → `0x17FC4`
    - `IRP_MJ_PNP` → `0x17F90`
  - Once per driver, creates the **control device** `\Device\es1371io` with the link `\DosDevices\es1371io` (`0x35C51`, `IoCreateUnprotectedSymbolicLink`). See [Control device](#control-device-es1371io).
- **`AddDevice`** (`0x10D76`): `PcAddAdapterDevice` with `StartDevice` = `0x10AAC`, at most 5 subdevices and a 0x288-byte device extension.
- **`StartDevice`** (`0x10AAC`):
  1. Splits the PnP resources into per-subdevice lists (`0x108F4`). It expects exactly one I/O port range and one interrupt.
  2. Creates the adapter object (`0x11306`, pool tag `PcCr`). Its `Init` (`0x11346`):
     - connects the interrupt (`PcNewInterruptSync`, service routine `0x11168`);
     - reads PCI configuration through a bus-interface IRP (`0x17ED2`): vendor and device IDs, revision, and subsystem IDs at offsets `0x2C`/`0x2E`;
     - builds the chip object (`0x16A70`, 0x1430 bytes) and initializes the chip (`0x16758`).
  3. Registers the adapter for power management (`PcRegisterAdapterPowerManagement`).
  4. Reads the saved mixer settings (`0x1C656`, see [Registry and files](#registry-and-files)).
  5. Creates the subdevices (helper `0x10450`).
  6. Applies `Config\Enable/Disable Joystick` (`0x10586`) and `Config\OutputMode` (`0x10808`, `0x16A04`).
  7. Registers the physical connections.

### Subdevices

| Name | Port | Miniport | INF name |
|---|---|---|---|
| `Topology` | PortTopology | `0x1322C` | mixer |
| `Wave` | PortWaveCyclic | `0x1F00F` | wave render and capture |
| `FMSynth` | PortDMus | `0x30E93` | "SB PCI Synthesizer" (`KSCATEGORY_SYNTHESIZER`) |
| `Uart` | PortMidi | PortCls's own UART miniport (`0x1389E`) | "SB PCI External MIDI" |

The UART subdevice is created only if MPU-401 mode is enabled and the joystick/UART checks pass
(code, `0x17DD8`, `0x106F2`). Despite its name, `FMSynth` is the wavetable software synth.

Physical connections (code): Wave pin 3 → Topology pin 0, Topology pin 9 → Wave pin 1, and
FMSynth pin 1 → Topology pin 6. These describe the mixer's layout to Windows. The synth's audio
does not travel through a separate hardware path: see [Audio path](#audio-path).

## Chip access

The chip is driven entirely through its I/O port range, `base` below (code). Accesses go through
small helpers (`0x139B2`–`0x13AC4`). Most registers have a cached copy in the chip object, so
read-modify-write operations usually skip the read.

**Powered-down mode:** while a flag in the chip object is set (offset `0xB4`), register writes only
update the cached copies, and sample-rate-converter writes go to a shadow array instead of the chip.
This is how the driver keeps state while the device is powered down (inferred: restored on power-up).

Accesses that race with the interrupt handler are synchronized with it (`0x13D34`, through the
interrupt-sync object).

| Offset | Register (public) | How the driver uses it (code) |
|---|---|---|
| `0x00` | Control | Byte 0 bit 3: UART enable. Byte 3 bits 0–1: gameport address select (written 3 = `0x218`). Bits 30–31: DAC1/DAC2 SRC bypass, set when the output rate is 48,000 Hz (late chips). |
| `0x04` | Status | Interrupt sources, read by the ISR (`0x13CC8`). Byte 3 bit 5 (bit 29): codec reset on late chips. |
| `0x08`/`0x09` | UART data / status-control | MPU-401 traffic in the ISR. |
| `0x0C` | Memory page | Selects which buffer descriptors appear at `0x30`–`0x3F`. |
| `0x10` | Sample-rate converter | SRC RAM access (`0x146F8`). The SRC is disabled during setup (`0x400000`). |
| `0x14` | AC97 codec | Codec reads and writes (`0x16E70`). Bit 30 = busy, bit 23 = read; polled up to 0x1000 times. |
| `0x18` | Legacy control | Cleared at startup (`0x13A36`). |
| `0x1C` | (late chips) | Written `0x02009200` at startup; `0x13E86` changes bits under mask `0x8004` (purpose not identified). |
| `0x20` | Serial control | Per-channel format: DAC1 bits 0–1, DAC2 bits 2–3, ADC bits 4–5 (stereo, 16-bit), plus interrupt enables (`0x14C9A`). |
| `0x30`–`0x3F` | Buffer descriptors | Page `0x0C`: `0x34` = DAC1 frame count, `0x3C` = DAC2. Page `0x0D`: `0x34` = ADC. The upper 16 bits give the current position (`0x1536A`). |

### Initialization (`0x16758`)

1. On late chips: pulse the codec reset (status bit 29), wait (110,000 port reads), then set
   control bits 16 and 17 and clear bit 18.
2. Write control byte 1 = 0 and byte 0 = `0x08` (UART on). The UART check (`0x17D76`) then decides
   whether to clear the UART bit again.
3. Set the gameport address (`0x218`), and clear the legacy and serial-control bytes.
4. Initialize the sample-rate converter (`0x15A36`). This matches Ensoniq's published reference
   sequence (public):
   - disable the SRC;
   - clear all 128 SRC RAM words;
   - set the truncation and integer registers for DAC1, DAC2 and ADC (`0x70`/`0x71`, `0x74`/`0x75`, `0x78`/`0x79` = `0x100`/`0x4000`);
   - set the volumes, with the ADC at `0x1000`;
   - set all three channels to 22,050 Hz (`0x1479A`);
   - enable the SRC.
5. Set up the codec (`0x17782`) and register `0x1C`.
6. On late chips: create the DPC and timer used by the extra interrupt.

### Interrupts

The interrupt service routine is `0x11168` (code). It loops while the status register shows any of
the bits in mask `0x200F`:

| Bit | Source (public) | Handling |
|---|---|---|
| 0–2 | ADC, DAC2, DAC1 | Notify the wave port. On **DAC1**, unless the device is powered down, **refill the software mixer's output buffer**: `0x22958`, given the current DAC1 position. Then acknowledge (`0x13CE8`). |
| 3 | UART | Drain received bytes (status `0x80` → read, notify the MIDI port) and feed the transmitter (status `0x04`). |
| 13 | Late-chip source (not identified) | Handled by `0x13EEE`, then a DPC (`0x140FA`) is queued. |

**The software mixer, and with it the MIDI synth, runs inside the interrupt handler**, at device
interrupt level. That is why loading a bank is refused above `PASSIVE_LEVEL` (the debug message
`softsyn_load_waveset: IRQL > PASSIVE_LEVEL, failing to avoid crash!`).

## Audio path

The driver mixes in software: render streams and the synth are mixed by the CPU into one output
buffer, which DAC1 plays (code unless marked).

- **Mixer setup** (`0x21CC8`): called from the wave miniport's init (`0x1E99B`). That init first sets
  DAC1 and DAC2 to 48,000 Hz, 16-bit stereo, then gives the mixer its output buffers: a DAC1
  buffer and a second one used for rear channels.
- **Mixer rate:** one of **22,050, 44,100 or 48,000 Hz** (table at `0x486E0`). It is chosen by
  Windows' DirectSound **"SRC Quality"** setting (the sample-rate conversion quality slider):
  value 1, 2 or 3 selects the rate in that order, default 1. It is read from
  `...\DirectSound\Mixer Defaults\SRC Quality` under the device's registry key (`0x3646E`,
  `0x21FDE`).
- **Speaker configuration:** from `...\DirectSound\Speaker Configuration` (`0x21F93`).
  - Quad, surround and 5.1 (values 3, 5, 6) select **4-channel output** when the hardware has two DACs. DAC2 then carries the rear pair.
  - Headphones (1) select a separate mode.
  - Everything else is stereo.
- **DAC programming** (`0x151B8`): sets DAC1 (and DAC2 for 4-channel output) to the mixer rate. At
  48,000 Hz it also sets the late-chip SRC bypass bits.
- **One mixing pass** (`0x228E1`): mixes 256 frames (128 or 256 at 22,050 Hz, depending on a
  setting) into float buffers. The sources are the wave streams, the synth (`0x22670`) and further
  streams (`0x21765`). It then converts and writes 16-bit samples into the DMA buffer (`0x2768D`,
  `0x27650`) and advances the write position, wrapping at the end of the buffer.
- **Refill** (`0x22958`): called from the ISR with the DAC1 position. It runs one or two passes
  depending on how far the write position is ahead of playback, keeping the buffer about half full.

### How the synth gets in

`0x22670` adds the synth to each pass (code):

1. If the synth has no samples left from its last block, it renders a new **256-frame block at
   22,050 Hz** (`0x31F4C`, the render function described in SYNTH.md). It renders only while
   the synth is active.
2. It converts the synth's 32-bit integer output to float, multiplies it by the left and right
   **synth gains**, and adds it to the mixer's buffers (`0x273FB`).
3. Before each block, the two gains move toward their targets, the Synth volume control values:
   - each step is at most `0x400000` in the float's bit pattern, a factor of about √2 (3 dB) per block;
   - the gain stays between `2^-16` and just under 1.0;
   - while a driver flag is set (presumably Synth Mute; inferred), the target is `2^-16`.

The synth always renders at 22,050 Hz. When the mixer runs at 44,100 or 48,000 Hz, its
22,050 Hz samples must be converted. The synth's input buffer is chosen per mixer rate, but the
conversion itself was not traced (inferred).

Reproducing the synth's sound exactly therefore also needs:
- the synth volume and mute settings;
- the mixer rate (SRC Quality) and the conversion at 44.1/48 kHz;
- the final float-to-16-bit conversion.

The synth's own output (`ecw_synth` in the library) is the part checked bit for bit.

## Waveset (bank) selection and loading

The bank is chosen in the driver's own registry key, under the device's class key (INF, code
`0x30ED5`):

```
<driver key>\Waveset
    Current   REG_DWORD  index of the bank to use (INF default 0)
<driver key>\Waveset\0000
    Filename  REG_SZ     "\DosDevices\%SystemRoot%\system32\drivers\eapci2m.ecw" (INF; %10% expanded)
    Title     REG_SZ     "2 Megabyte General MIDI"
<driver key>\Waveset\0001 ...  more banks, same layout
```

1. Read `Waveset\Current` and format it as four decimal digits (`0000`–`9999`).
2. Read `Filename` from that subkey (up to 256 bytes). It is an NT path, opened with
   `ZwCreateFile`.
3. Load it with `softsyn_load_waveset` (`0x311A8`; checks are in SYNTH.md and FORMAT.md).
4. If loading fails, try again with subkey `0000` (`0x36107`), so a broken entry falls back to the
   default bank.

**When banks are (re)loaded:** from a synth miniport method (`0x3083F`; presumably at start, inferred), and when the control
panel changes settings. The control panel writes `Waveset\Current` (and `Config\OutputMode`), then
sends the "update properties" IOCTL. The driver compares the registry with its loaded state
(`0x35E30`) and reloads the bank only if the index changed (`0x36107`). The settings value
`LockWaveSet` and a "Lock Waveset" control also exist (purpose presumably to block changes;
inferred).

## Control device `es1371io`

`\\.\es1371io` accepts `DeviceIoControl` requests (`0x3620B`, `0x362DF`) (code). All codes are
`FILE_DEVICE_UNKNOWN` (`0x22`), `METHOD_BUFFERED`.

| Code | Function | Action |
|---|---|---|
| `0x220204` | `0x81` | Read a driver global (4 bytes; purpose not identified). |
| `0x220208` | `0x82` | Write that global. |
| `0x220214` | `0x85` | Set **synth reverb** 0–3. |
| `0x220218` | `0x86` | Set **synth chorus** 0–3. |
| `0x220220` | `0x88` | Copy the contents of one of the mixer's 64 internal buffers (index in the input). |
| `0x220228` | `0x8A` | Copy the **mixer's output buffer** (the 16-bit DAC1 buffer). |
| `0x22022C` | `0x8B` | Set a 0–3 mode (`0x262B4`; not identified). |
| `0x220230` | `0x8C` | **Update properties** (debug text `IOID_UPDATE_PROPERTIES`): re-read the registry and reload the bank if needed. |
| `0x220234` | `0x8D` | Set a 0–3 mode (`0x229BF`; not identified). |
| `0x220244` | `0x91` | Read an AC97 codec register (index ≤ `0x7E`, 2 bytes back). |
| `0x220248` | `0x92` | Return a 36-byte chip status block (`0x14556`). |

Unknown codes fail with `STATUS_INVALID_PARAMETER`. The reverb and chorus values are the same
switches the synth reads. The 0x8A request is a simple way to capture what the driver actually
outputs, which could serve the recording comparison listed in SYNTH.md.

## Registry and files

**Device settings** (`0x1C656`, under the driver key's `Settings` and `Config` subkeys) (code):

- **Volumes and mutes:** `*Vol_Left`/`*Vol_Right`, `*Mute`, `*CapVol_*` (capture) for Wave,
  Synth, CD, LineIn, Aux, Video, Mic, Phone, Mix, LineOut, Master, plus `RearVolume`.
- **Synth:** `SynthReverb`, `SynthChorus`, `SynthSpatial`, `SynthMute`, `SynthVol_Left`/`_Right`.
- **Features and permissions:** `Allow*` (Aux, CDDA, EQ, LineIn, Mic, Modem, Starter, Tone,
  Video), `EnableCDDA`, `CDDADrive`, `CDDADriveMask`, `EnableEQ`, `EnableTone`, `MasterBass`,
  `MasterTreble`, `BassFC`, `TrebleFC`, `Hill*`/`Valley*` (equalizer), `MicBoost`, `PhoneBoost`,
  `AnalogBoost`, `EchoOn`.
- **Hardware modes:** `MPU401Mode`, `MidiRouting`, `SBEmulatiom` (sic), `SPDIFFlags`, `SPDIFRec`,
  `OutputMode`, `SpeakerConfig`, `VirtualIRQ`, `CrystalWait`, `WaveInMux`,
  `Enable/Disable Joystick`, `JoystickPortPresent`.
- **Other:** `LockWaveSet`, `Language`, `Starter`/`RunStarter`, `Refresh`, `RealDriverVersion`
  (compared with `5.12.01.5017`), and a `CopyProt` value.

**Elsewhere:**

- `HKLM\System\CurrentControlSet\Control\MediaCategories\` and `HKLM\SOFTWARE\Creative Tech\`:
  the mixer's display name (`MixerName`) (`0x19516`, `0x19AAA`).
- The DirectSound keys described under [Audio path](#audio-path).
- `\systemroot\Lang.ini` with the version of `USER32.dll`: the language (`0x1A357`).
- `\systemroot\settings.ini` values `Product`, `Resource`, `Update` (`0x1A6D2`).

**Mixer controls** exposed through the topology (control names in the binary): per-source volume,
mute and capture; Synth Chorus, Synth Reverb, Synth Spatializing; S/PDIF; CD digital audio
(CDDA); Speaker EQ; tone controls; MPU401 Mode; Sound Blaster Emulation; Midi Routing;
Lock Waveset; Use Virtual IRQ; Starter; Crystal Wait.

## Power management

The adapter object implements PortCls power management (registered in `StartDevice`), and the
driver hooks `IRP_MJ_POWER` for its own and the control device (code). While powered down, chip
writes go only to the cached copies and the SRC shadow array, and the ISR skips the mixer refill.
The restore sequence on power-up was not traced.

## Not covered

- The wave miniport's streaming details: DMA buffer allocation (`IoGetDmaAdapter` at
  `0x1873C`/`0x18856`), position reporting, capture.
- The topology miniport's node layout, and how each control maps to codec registers.
- The sample-rate conversion from 22,050 Hz when the mixer runs at 44.1 or 48 kHz, and the
  float-to-16-bit conversion.
- S/PDIF, gameport, Sound Blaster emulation (`sbemul.sys`), A3D.
- The purpose of status bit 13, register `0x1C` and the control bits 16–18 on late chips.
