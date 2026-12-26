@echo off
rem Builds the legacy driver and its tool (x86, no C runtime) with Visual C++.
rem Run from a "x86 Native Tools" (vcvars32) command prompt:
rem     build.cmd [OUTPUT_DIR]          (default ..\..\build\legacy)
setlocal
set HERE=%~dp0
set ROOT=%HERE%..\..
set OUT=%~1
if "%OUT%"=="" set OUT=%ROOT%\build\legacy
if not exist "%OUT%\obj" mkdir "%OUT%\obj"

set CFLAGS=/nologo /c /O2 /Oi- /GS- /Gy /arch:IA32 /Zl /W4 /DNDEBUG /I"%ROOT%\lib\include" /Fo"%OUT%\obj\\"
set LFLAGS=/nologo /NODEFAULTLIB /SUBSYSTEM:WINDOWS,5.01 /DYNAMICBASE:NO /NXCOMPAT:NO /SAFESEH:NO /MANIFEST:NO /DEBUG:NONE /OPT:REF /OPT:ICF
set LIBSRC="%ROOT%\lib\src\ecw.c" "%ROOT%\lib\src\ecw_voice.c" "%ROOT%\lib\src\ecw_synth.c" "%ROOT%\lib\src\ecw_fx.c"
set LIBOBJ="%OUT%\obj\ecw.obj" "%OUT%\obj\ecw_voice.obj" "%OUT%\obj\ecw_synth.obj" "%OUT%\obj\ecw_fx.obj"

cl %CFLAGS% "%HERE%ecwlmidi.c" "%HERE%ecwlmidicfg.c" "%HERE%minicrt.c" %LIBSRC% || exit /b 1

link %LFLAGS% /DLL /ENTRY:DllMain /DEF:"%HERE%ecwlmidi.def" /OUT:"%OUT%\ecwmidi.dll" /IMPLIB:"%OUT%\obj\ecwmidi.lib" ^
    "%OUT%\obj\ecwlmidi.obj" "%OUT%\obj\minicrt.obj" %LIBOBJ% kernel32.lib user32.lib advapi32.lib winmm.lib || exit /b 1

link %LFLAGS% /SUBSYSTEM:CONSOLE,5.01 /ENTRY:start /OUT:"%OUT%\ecwlmidicfg.exe" ^
    "%OUT%\obj\ecwlmidicfg.obj" "%OUT%\obj\minicrt.obj" %LIBOBJ% kernel32.lib user32.lib advapi32.lib winmm.lib || exit /b 1

rem The header patcher runs on the build machine, so it uses the normal runtime.
cl /nologo /O2 /W4 /D_CRT_SECURE_NO_WARNINGS "%HERE%setpever.c" /Fo"%OUT%\obj\\" /Fe"%OUT%\obj\setpever.exe" >nul || exit /b 1
"%OUT%\obj\setpever.exe" "%OUT%\ecwmidi.dll" 3 10 || exit /b 1
"%OUT%\obj\setpever.exe" "%OUT%\ecwlmidicfg.exe" 3 10 || exit /b 1
endlocal
