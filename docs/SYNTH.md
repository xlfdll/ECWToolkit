# AudioPCI software synth: reverse-engineering notes

The AudioPCI chips have no wavetable hardware: the MIDI synth runs inside the driver and mixes
into PCM. These notes describe it, from two drivers:

| Driver | CPU | Notes |
|---|---|---|
| `eapci40.sys` (NT 4.0, from `ES1370_ALPHA.iso`) | DEC Alpha | Full debug symbols. Older build of the same synth. |
| `sbpci.sys` 5.12.01.5017 (2002) | x86 | Latest driver; loads v3 banks directly. No symbols. **Reference for sound.** |

The two share the synth code: the same tables (byte for byte), the same constants, and the same
voice-structure offsets. So Alpha symbol names identify the x86 functions. Addresses below are
Alpha (symbol) / x86 (virtual address, image base `0x10000`). Tools: [re/](../re/). The rest of
the driver (chip, mixer, bank selection, control interface) is in [DRIVER.md](DRIVER.md).

Status: **done** = implemented in `lib/src/ecw_voice.c` or `lib/src/ecw_synth.c`. The whole
synth, from MIDI messages to the integer stereo output with effects, now produces the same
output as the driver's own code, bit for bit (see [Verification](#verification)).

## Bank loading — done

`softsyn_load_waveset` (Alpha `0x144F0`, x86 `0x311A8`):

- Reads the whole file into one pool allocation. The Alpha build starts at buffer + 1, which aligns
  the samples of v2 banks; the x86 build reads from buffer + 0.
- Checks only the `ECLW` signature (x86 also accepts `CHUK` split banks, see FORMAT.md).
- Stores a pointer and size for every table:

| Directory | Alpha symbol | x86 global |
|---|---|---|
| `0x704` bank map | `programmap_map_ptr` | `0xA2830` |
| `0x710` drum kit map | `drummap_map_ptr` | `0xA9C50` |
| `0x71C` program maps | `program_map_array_ptr` | `0xA9C54` |
| `0x728` drum maps | `drummap_array_ptr` | `0xA9C48` |
| `0x734` instruments | `program_array_ptr` | `0xA9BE0` |
| `0x740` patches | `ws_array_ptr` | `0xA9C4C` |
| `0x750` array #1 | `category_array_ptr` | `0xA2844` |
| `0x75C` array #2 | `checksum_array_ptr` | `0xA2848` |
| `0x768` array #3 | `wave_desc_index_array_ptr` | `0xA2834` |
| `0x774` sample headers | `wave_descriptor_array_ptr` | `0xA9C44` |
| `0x784` samples | `WaveData_ptr` | `0xA282C` |

x86 state: 16 channels at `0xA9C60` (0x15B bytes each, pointers at `0xA9C00`); 128 voices at
`0xA2860` (0xE3 bytes each, pointers at `0xA99E0`); per-voice playback blocks of 64 bytes at
`0x54190` (Alpha `nottoControl`).

## Note-on — done

**Instrument** — `EGS_get_program` (Alpha `0x1F150`):

- Drum path if the channel is MIDI channel 10, or its bank value is 100: `drummap[kitmap[program]][key]`
  (keys ≥ 128 use entry 127).
- Otherwise `program_map[bankmap[bank]][program]`. The driver does not range-check these.
- Type 255 (regions): byte 1 = 0 compares the key, non-zero compares the velocity. 7 entries of
  (u16 instrument, u8 maximum) from byte 2; the first entry with value ≤ maximum wins. One level only.

**Layers** — `EGS_key_down` (Alpha `0x1F330`), by instrument byte 1:

| Sub-type | Voices |
|---|---|
| 0 | layer 1 (bytes 3–12) |
| 1 | layer 1 and layer 2 (bytes 13–22) |
| 2 | layer 1 if key ≤ byte 2, else layer 2 |
| 3 | layer 1 if velocity ≤ byte 2, else layer 2 |
| other | none |

Drum channels first silence the key's previous note, or with an exclusive group (layer 1 byte 9,
low 3 bits) the last note of that group.

**Pitch and sample** — `EGS_setup` (Alpha `0x1F5C0`, x86 around `0x34860`). Pitches are signed
16-bit values in 1/256 semitone:

```
base   = (key + coarse) * 256 + fine                      key scale 0 (patch 0x02)
       = (key + 2 * coarse) * 128 + fine + 0x1E00         key scale 2: 24 keys/octave around 60
       = coarse * 256 + fine + 0x3C00                     key scale 1: fixed at note 60
note   = ((base + 128) >> 8) - patch[0x10]                note that picks the sample
sample = get_wave_ptr(patch[0x0B], patch[0x0D], note)
target = base + sample.tune + 0x531                       16-bit wrap; tune = s16 at sample+2
```

(coarse and fine are the layer's signed bytes 4 and 5.)

**Sample selection** — `get_wave_ptr` (Alpha `0x21C10`):

```
ref = patch[0x0B] (0 if > 400);  want = u16 patch[0x0D] (1 if 0)
a = array1[ref]
if a == 0xFFFF: a = 0
elif array2[a] != want:
    try a+1, a+2, ... while the previous entry's checksum is non-zero; keep the first
    whose checksum == want, else fall back to array1[ref]
h = array3[a]; while sample[h].max_note < note: h++
```

So array #2 holds checksums that tell alternative sample sets apart, and patch `0x0D` is not
"detune" as the 2009 specification says.

## Pitch to playback rate — done

- `pitch_to_freq` (Alpha `0x23D70`, x86 `0x35940`): clamp to ±0x47FF, then
  `FREQUENCY_TABLE[(p mod 3072) / 2]` shifted by the octave. The table (Alpha `0x23E40`, x86
  `0x3A400`) is exactly `round(2048 * 2^(i/1536))`.
- `notto_start_voice` (Alpha `0x1DC70`, x86 `0x33EDE`): increment = `freq << 5`; the sample
  position is 16.16 fixed point. So at pitch 0 a sample plays at one frame per output frame.
- **Output rate: 22050 Hz.** Measured: with this formula, the eight 2 MB piano samples land within
  about 10 cents of equal temperament at 22050 Hz. (Real pianos are stretched, so some error is
  expected.)
- Running pitch, every update (`compute_freq_filter_vol`, Alpha `0x212D0`):
  `target` (with glide) + channel pitch bend (`channel+0x14B`) + `LFO * patch[0x01] >> 10`
  + `pitch envelope * patch[0x00] >> 8`.

## Control rate and voice update — done

The synth works in blocks of **256 frames** (11.6 ms at 22050 Hz). Before each block it updates
every voice once (x86 `0x31F4C`), then mixes the block (`0x32380`). MIDI events therefore take
effect at block boundaries. Per voice (`0x342F9`):

1. Pitch envelope step (only if patch `0x00` ≠ 0); wave envelope step and wave choice (transwave
   samples only); amplitude envelope step.
2. LFO step, with the channel's mod wheel (CC 1) added to the LFO depth.
3. Pitch and gain (`compute_freq_filter_vol`, `0x34092`), then playback update (`0x33E68`).
4. The voice is freed when the amplitude envelope reaches the off state.

## Envelopes — done

`0x35501`–`0x35914`. State: increment, level, target (32-bit), stage, velocity scale (u16), key
time (s16). Patch bytes: see FORMAT.md.

- **Start** (`env_start_attack`): level 0, target = scale × level₀. Time = time₀ + CC 73 − 64 −
  (velocity × byte 11 >> 7). Time ≤ 0 jumps to the target; otherwise
  increment = target / ENV_TIME[min(time, 100)] + 1. Key time = (66 − key) × s8 byte 12 >> 6.
- **Segments** (`env_next_stage`): 0→1→2→3 use levels 1–3 and times 1–3 (+ key time). After
  segment 3: mode 0 holds (sustain), mode 1 releases, mode 2 loops to segment 0.
- **Increment** (`compute_env_increment`): (target − level) / ENV_TIME[min(time, 100)]. When that
  is 0 the envelope holds instead: increment 1, target = level + ENV_TIME[time]. A segment with
  equal levels is a hold of that many blocks.
- **Step**: level += increment; the target is reached when (level > target) ≠ (increment < 0).
- **Release** (`env_go_into_release`): time = byte 9 + CC 72 − 64 − (velocity × s8 byte 0 >> 7),
  clamped to 1–100; increment = −level / ENV_TIME[time], target 0. Note-off uses the note-on
  velocity. Mode 1 envelopes ignore note-off.
- After release: increment −1 to 0, then off. An amplitude envelope that reaches target 0 in any
  stage except 0 and 6 jumps to the end of release.
- **Velocity scale** = 65024 − 4 × byte 10 × (128 − velocity), computed as a u16.
- ENV_TIME (x86 `0x3A268`): 101 entries, in blocks; index 100 = 32000 (practically infinite).

## LFO — done

`lfo_init` (`0x3574E`), `lfo_update` (`0x357A7`). Phase u16, high byte indexes LFO_WAVES (x86
`0x3B270`): a 256-step triangle, ±127.

- Start: phase = byte 3 << 9; rate = LFO_RATE[byte 1] (x86 `0x3A338`, 100 entries, phase step per
  block); depth starts at 0 and rises by (byte 0 << 7) / ENV_TIME[byte 2] per block to byte 0 << 7.
- Each block: depth step; phase += rate; when the high byte changes,
  output = wave[high byte] × ((depth >> 7) + CC 1).
- Pitch: + output × s8 patch `0x01` >> 10 (1/256 semitones).

Both tables are indexed without bounds checks: rate ≥ 100 reads the frequency table that follows;
the library reproduces that.

## Volume and pan — done

Gains are IEEE single-precision bit patterns, added as integers: +0x800000 doubles the gain
(+6.02 dB). The driver clamps them to [2⁻¹⁶, 0.99988].

```
gain = VOL[CC 11] + VOL[CC 7]                       MIDI_VOLUME_TABLE, x86 0x3B008
     + 0x38D40000 + layer amplitude × 0x154000       1 dB per amplitude unit
     + amplitude key scaling                          patch 0x03-0x05, -0x1C555 per key and unit
     + amplitude envelope level × 12
```

The amplitude envelope is therefore linear in dB: the full range of 127 × 65024 is about 71 dB.
VOL is a piecewise-linear dB curve with 0 at 127 (embedded in the library as is).

**Pan:** with channel pan P (CC 10) and layer pan L (signed): P ≤ 64 gives (L + 64) × P >> 6,
otherwise 127 − ((63 − L) × (127 − P) >> 6). The result chooses one of **five buses**:
(pan + 16) >> 5. The mixer sums them into stereo:

```
left  = bus0 + bus1 + bus2 + 0.25 × bus3
right = bus4 + bus3 + bus2 + 0.25 × bus1
```

**Pitch bend** (`0x31A00`): ((LSB >> 5) + MSB × 4 − 256) × range, or range × 256 when MSB = 127.
Range = RPN 0 (default 2).

## Mixer — done

`0x32380`, voice loops `0x34E50` (constant gain) and `0x34BA0` (gain ramp), with x87 floating
point.

- Position: 16.16 frames; increment = frequency << 5.
- **Linear interpolation with 16 steps**: s0 + (s1 − s0) × ((position >> 12) & 15) / 16.
- When gain or pan changes, the gain bit pattern ramps linearly over the next 256 frames
  ((new − old) >> 8 per frame). During sustain the gain is not updated unless a controller
  changes it.
- Voices at or below 2⁻¹⁰ (−60 dB) are not mixed; they are stopped if their gain is falling.
- At the loop end the position wraps to the loop start; the frame after the loop end is used for
  interpolation, as in memory. Loop modes (x86 table `0x3A244`): flags & 7 = 2–6 loop, 0, 1 and 7
  play once; transwave samples always loop.
- **Exact sample positions.** The header stores start, loop start and end in 1/16 frames, and
  some are not whole frames (32 of the 237 samples in the 2 MB bank). The slot starts at the
  start frame with the fraction in its position; the loop goes back to the whole frame of the
  loop start, and its length is end − loop start in 1/16 frames (`0x33EDE`).
- **MIDI channel 10 one-shots** (loop modes 0 and 1) play unpitched: one sample frame per output
  frame, no interpolation, the gain fixed at its starting value and no loop (`0x34F80`,
  `0x35415`). Such a sound always plays to the end of its sample.
- Blocks are mixed in one of three ways: a block that stays before the end in one loop, and one
  that reaches it in groups of 8 frames, frame by frame in the group where the end falls
  (`0x35055`). The position is then rebased so it stays under one frame.
- The synth's stereo output is integer; the driver then scales it by the synth volume control and
  adds it to its other audio. `ecwrender` writes it at full volume and clips to 16 bits.

## Layer delay and voice start — done

The layer delay (big-endian u16 at layer byte 6) is counted down by 11 per block (about one per
millisecond). Before a voice starts, its amplitude envelope takes one step. A melodic voice that
reuses a slot still sounding above −60 dB starts one block later.

## Reverb and chorus — done, verified bit for bit

Both apply to the **whole synth output**, not per channel: CC 91 and CC 93 have no effect. They
run after the bus mix on the integer stereo block, fed with a copy of it taken before either
effect (`0x32748`). Chorus runs first, then reverb adds its output. User mode switches them with
two driver control codes (`0x22021C`: chorus 0–3, `0x220218`: reverb 0–3), from the "Synth Chorus"
and "Synth Reverb" mixer controls; their defaults are kept in user mode and are not known here.

**Chorus** (DoChor, `0x32860`; ClearChorus `0x3280D`). A stereo delay of about 384 frames
(17.4 ms). The left read point is at 385 + d frames, the right at 384 − d, with linear
interpolation in 1/512 steps. d sweeps between −16 and +16 frames as a triangle: one frame per 512
output frames, about 3 s per cycle. Mode 1 or 3 outputs (dry + chorus) / 2; mode 2 outputs
dry + chorus.

**Reverb** (DoRev, `0x32AA0`; ClearReverb `0x329C9`). All integer arithmetic.

1. Input: (left + right) >> (6 − mode), so modes 1–3 are 6 dB apart.
2. Pre-filter: s = x + x/8 + s₋₁/4.
3. Diffusion: four allpass filters, with gains ½, ½, ¾, ½ and delays 103, 77, 256 and 203 frames.
4. Two cross-coupled loops, both fed with the diffusion output. Each loop is: allpass (256 or 512
   frames, sign inverted), delay line (3328 or 3072 frames), one-pole low-pass (¾ + ¼), gain
   (about 0.66 or 0.69), allpass (768 or 1024 frames), delay line (2816 or 2048 frames). The end of
   each loop feeds the start of the other at half level.
5. Output: eight taps per side from the four delay lines, added to the output.

Shift rounding makes the loops settle at a small DC offset (about +7 on a 16-bit scale,
−72 dBFS) instead of silence; the driver does the same.

The translation in `lib/src/ecw_fx.c` was checked against the driver's code, run in an emulator:
see [re/verify](../re/verify/).

## Voice allocation — done, verified bit for bit

`alloc_voice` (`0x33949`), 128 voices (the count comes from `0x561B4` and nothing changes it):

1. **Released-voice cap.** Count the voices that are sounding: in use, active in the mixer and
   not already being cut off. If there are 24 or more, find the best victim among them (rule
   below) and, if it is a released voice (priority `0xE570`, −6800), start a fast ramp-down on it.
   The voice keeps running until its envelope ends, but stays silent.
2. **New voice.** The first free voice in index order. If none is free, steal the best victim
   among all voices and fast-ramp it down; the new note reuses it at once.

Victim rule: lowest priority first, and among equal priorities the highest age. Priorities are
`0x1A90` at note-on, 0 once the amplitude envelope reaches its first decay segment, and −6800
after note-off. Age counts control blocks since note-on (capped at 65535). A quirk is kept: when
a lower priority is found, the best age so far is not reset.

Fast ramp-down (`0x33E11`) moves the slot's gain to 2⁻¹⁶ over one block and marks it (flag
bit 31); the update routine keeps renewing that ramp, and once the gain is at or below −60 dB the
mixer stops the slot. A new note in a slot whose gain is still at or above −60 dB starts one block
late, so the old sound can fade first, except on drum channels.

**No mono mode, portamento or FM.** `EGS_setup` has a legato path and an FM path, but in this
driver the note-on dispatcher always passes 0 for the voice to reuse, and the FM switch
(`0x77651`) is never written. Portamento controllers therefore have no effect, as in the driver.

## MIDI messages — done

Dispatcher `0x3220A` (one packed message: status, data 1 << 8, data 2 << 16). Note-on with
velocity 0 is a note-off. System messages are not handled.

- **Note-on** (`0x3177F`): soft pedal (CC 67 ≥ 64) changes the velocity to 15 below 49, else to
  velocity − 34. Drum channels first silence the previous note on the key, or with an exclusive
  group the group's last key.
- **Note-off** (`0x31FFD`): nothing if the key is held by sostenuto; with sustain (CC 64 ≥ 64)
  the key is marked; otherwise every voice of the channel on that key goes into release, with its
  note-on velocity.
- **CC 64 < 64** releases the marked keys. **CC 66 ≥ 64** copies the keys down to the sostenuto
  set; **CC 66 < 64** releases (or, with sustain down, marks) the sostenuto keys no longer down.
- **CC 120, 124–127** free every voice of the channel at once. **CC 123**: sustain off,
  sostenuto off, then note-off for each key down.
- **CC 121**: all controllers to 0, then CC 7 = 100, CC 10 = 64, CC 11 = 127, CC 72 = CC 73 = 64,
  CC 91 = 24, CC 100 = CC 101 = 127; bend 0, bend range 2. Bank, program and the key sets stay.
- **CC 0** sets the bank; **CC 32** sets it when non-zero. **CC 6** sets the bend range when
  RPN 0 is selected (CC 101 = CC 100 = 0); NRPN with CC 99 = 1 deselects it. Other RPNs and NRPNs
  are stored and unused. CC 7, 10 and 11 recompute volume and pan of all the channel's voices.
- Program change stores the program; channel pressure is stored and unused; polyphonic pressure
  is ignored.

## Driver quirks kept

The library reproduces these on purpose, since they change the sound:

- **Current channel.** The driver keeps the channel of the last note-on, note-off or pedal event
  in a global (`0xA283C`). When an envelope goes into release by itself (mode 1 after its last
  decay), its release time uses CC 72 of *that* channel, not the voice's own.
- **Reused voices are not cleared.** Setting up a voice leaves the LFO output, the envelopes the
  new note does not use (pitch envelope without depth, wave envelope without transwave) and a few
  other fields as the slot's previous note left them. The LFO output, for one, bends the pitch
  of the new note until the LFO's next phase step.
- **Fast ramp-down centers the pan.** Cutting a voice off moves its slot to the center bus.
- **The first frame of an 8-frame group** in the crossing loop gets the gain of the frame after
  the group (gain + 8 ramp steps).
- **End check overflow.** The test for whether a block stays before the end adds 256 increments
  to the position in 32 bits. At extreme pitch (an increment of 16 frames or more, for example a
  high note with a large bend) it overflows, the slot runs past the end of its sample and of the
  bank, and the driver plays whatever memory follows. The library does the same arithmetic and
  reads silence past the bank.

## Verification

All checks run the driver's own code in the Unicorn emulator and compare bit for bit
([re/verify](../re/verify/)):

| Part | Cases | Result |
|---|---|---|
| Reverb and chorus | 1,280 blocks, all 16 settings | identical |
| Envelopes, LFO, pitch | 20,000 random states | identical |
| Voice allocation | 3,000 random voice states | identical |
| Mixer (one block of random slots) | 12 cases × 4 blocks, both x87 precisions | identical |
| Voice gain, pan and frequency | 20,000 random states | identical |
| **Whole synth, end to end** | 16 random MIDI streams, 13,200 blocks (2.5 minutes of output), 86,680 events, 2, 4 and 8 MB banks, effects off and on, up to all 128 voices | identical |

The end-to-end check loads a bank into the emulated driver, feeds the same MIDI messages to its
dispatcher and the library, and compares every block of integer output.

## To do

1. **Comparison with the real driver** — record the same MIDI in the ES40 VM and compare. This
   covers what the emulator cannot: the driver's output volume control and its mixing with
   other audio.
