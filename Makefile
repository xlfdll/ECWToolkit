# ECWToolkit - works with GNU make and BSD make. CMake is also supported.
# Windows (MSVC): cl /O2 /Ilib\include lib\src\*.c tools\ecwtool.c /Fe:ecwtool.exe
#                 cl /O2 /Ilib\include lib\src\*.c tools\ecwrender.c tools\smf.c /Fe:ecwrender.exe
#                 cl /O2 /Ilib\include lib\src\*.c tools\ecwplay.c tools\smf.c tools\audio_winmm.c
#                    tools\midiin_winmm.c winmm.lib /Fe:ecwplay.exe
#                 cl /O2 tools\ecwconvert.c
#
# ecwplay's audio output: none by default (raw PCM to stdout only). On Linux:
#   make PLAY_AUDIO=tools/audio_alsa.c PLAY_LIBS=-lasound

CC     ?= cc
CFLAGS ?= -O2 -std=c99 -pedantic -Wall -Wextra
OBJS    = ecw.o ecw_voice.o ecw_synth.o ecw_fx.o
PLAY_AUDIO = tools/audio_none.c
PLAY_LIBS  =

all: ecwtool ecwrender ecwplay ecwconvert

ecw.o: lib/src/ecw.c lib/include/ecw.h
	$(CC) $(CFLAGS) -Ilib/include -c -o ecw.o lib/src/ecw.c

ecw_voice.o: lib/src/ecw_voice.c lib/include/ecw_voice.h lib/include/ecw.h
	$(CC) $(CFLAGS) -Ilib/include -c -o ecw_voice.o lib/src/ecw_voice.c

ecw_synth.o: lib/src/ecw_synth.c lib/include/ecw_synth.h lib/include/ecw_voice.h lib/include/ecw.h lib/src/ecw_internal.h
	$(CC) $(CFLAGS) -Ilib/include -c -o ecw_synth.o lib/src/ecw_synth.c

ecw_fx.o: lib/src/ecw_fx.c lib/src/ecw_internal.h
	$(CC) $(CFLAGS) -Ilib/include -c -o ecw_fx.o lib/src/ecw_fx.c

libecw.a: $(OBJS)
	ar rcs libecw.a $(OBJS)

ecwtool: tools/ecwtool.c tools/version.h libecw.a
	$(CC) $(CFLAGS) -Ilib/include -o ecwtool tools/ecwtool.c libecw.a -lm

ecwrender: tools/ecwrender.c tools/smf.c tools/smf.h tools/version.h libecw.a
	$(CC) $(CFLAGS) -Ilib/include -o ecwrender tools/ecwrender.c tools/smf.c libecw.a -lm

ecwplay: tools/ecwplay.c tools/version.h tools/smf.c tools/smf.h tools/audio.h tools/midiin.h tools/midiin_posix.c $(PLAY_AUDIO) libecw.a
	$(CC) $(CFLAGS) -Ilib/include -o ecwplay tools/ecwplay.c tools/smf.c tools/midiin_posix.c $(PLAY_AUDIO) libecw.a $(PLAY_LIBS) -lm

ecwconvert: tools/ecwconvert.c
	$(CC) $(CFLAGS) -o ecwconvert tools/ecwconvert.c

clean:
	rm -f $(OBJS) libecw.a ecwtool ecwtool.exe ecwrender ecwrender.exe ecwplay ecwplay.exe ecwconvert ecwconvert.exe *.obj

.PHONY: all clean
