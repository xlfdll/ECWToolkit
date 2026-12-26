# Verification against the driver

These scripts run routines of the x86 driver `sbpci.sys` 5.12.01.5017 in the Unicorn CPU emulator
and compare their results with the library's, bit for bit. The routines tested use no imports, so
they run without Windows. Needs Python with `unicorn` and `pefile`, a C compiler, and the driver
file (not included).

## Effects: reverb and chorus

```
cc -O2 -I../../lib/src -o fxtest fxtest.c ../../lib/src/ecw_fx.c
python gen.py in.bin SEED BLOCKS MODE        # MODE: CHORUS,REVERB (e.g. 0,2) or "cycle" for all 16
./fxtest in.bin mine.bin                     # the library
python emu.py sbpci.sys in.bin drv.bin       # the driver, emulated
python cmp.py mine.bin drv.bin
```

`emu.py` runs ClearReverb (`0x329C9`) and ClearChorus (`0x3280D`), then for each block writes the
input to the driver's output and dry buffers (`0x53190`, `0x53990`), sets the effect switches
(`0x56190`) and calls DoChor (`0x32860`) and DoRev (`0x32AA0`).

Result: 655,360 values over 1,280 blocks, all 16 chorus and reverb combinations, identical.

## Envelopes, LFO and pitch

```
cc -O2 -I../../lib/include -I../../lib/src -o coretest coretest.c ../../lib/src/ecw.c ../../lib/src/ecw_voice.c ../../lib/src/ecw_fx.c -lm
python core.py sbpci.sys ./coretest 20000
```

Random states and parameters, including out-of-range values, through env_start_attack
(`0x35520`), env_next_stage (`0x35804`), env_go_into_release (`0x35671`), env_key_up (`0x35914`),
compute_env_increment (`0x356F9`), lfo_init (`0x3574E`), lfo_update (`0x357A7`) and pitch_to_freq
(`0x3592F`). `coretest.c` includes `ecw_synth.c` to reach its internal functions.

Result: 20,000 cases, identical.

## Voice allocation

```
cc -O2 -I../../lib/include -I../../lib/src -o alloctest alloctest.c ../../lib/src/ecw.c ../../lib/src/ecw_voice.c ../../lib/src/ecw_fx.c -lm
python alloc.py sbpci.sys ./alloctest 3000
```

Random states of all 128 voices (in use or free, priority, age, mixer active, being cut off,
gain) through alloc_voice (`0x33949`); compares the voice chosen and the voices sent into a fast
ramp-down. Result: 3,000 cases, identical.

## Mixer

```
cc -O2 -I../../lib/include -I../../lib/src -o mixtest mixtest.c ../../lib/src/ecw.c ../../lib/src/ecw_voice.c ../../lib/src/ecw_fx.c -lm
python mix.py sbpci.sys ./mixtest CASES BLOCKS [FPCW] [SEED]
```

Random slots (position, increment, gain, ramp, loop, pan) over random sample data through the
mixer pass (`0x32380`): the voice loops, the five pan buses and the stereo conversion. `FPCW`
sets the x87 precision (`0x27F` double, the default, or `0x37F` extended). Result: 8 cases × 4
blocks at `0x27F` and 4 × 4 at `0x37F`, identical.

## Voice gain, pan and frequency

```
cc -O2 -I../../lib/include -I../../lib/src -o computetest computetest.c ../../lib/src/ecw.c ../../lib/src/ecw_voice.c ../../lib/src/ecw_fx.c -lm
python compute.py sbpci.sys ./computetest CASES
```

Random voice and channel states through compute_freq_filter_vol (`0x34092`): pitch with bend,
LFO and pitch envelope, volume, expression, pan and the amplitude envelope. Result: 20,000 cases,
identical.

## Whole synth, end to end

```
cc -O2 -I../../lib/include -I../../lib/src -o e2etest e2etest.c ../../lib/src/ecw.c ../../lib/src/ecw_voice.c ../../lib/src/ecw_fx.c -lm
python e2e.py sbpci.sys ./e2etest BANK.ECW SEED BLOCKS [EVENTS_PER_BLOCK]
E2E_FX="1 2" python e2e.py ...     # with chorus 1 and reverb 2
```

Loads the bank into the emulated driver with the tail of its loader (`0x3153F`–`0x3162A`: synth
initialization and table pointers), then generates random MIDI: notes on several channels
including drums, program and bank changes, pitch bend, pressure, and the controllers the synth
uses (volume, pan, expression, pedals, release and attack time, RPN/NRPN, reset and all-off
messages). The same messages go to the driver's dispatcher (`0x3220A`) and to the library, and
every block of integer output (`0x53190` after `0x31F4C`) is compared. The bank is followed by
zeroed memory, because at extreme pitch the driver reads past the end of the bank (see
docs/SYNTH.md, driver quirks). On a difference it prints the first block and value that differ
and the events just before; set `E2E_DUMP=file` to save the event list.

Result: 16 streams, 13,200 blocks, 86,680 events, on the 2, 4 and 8 MB banks, with and without
effects, up to all 128 voices sounding: identical.
