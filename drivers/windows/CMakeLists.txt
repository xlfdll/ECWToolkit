# Windows MIDI driver (ecwmidi_<arch>.dll) and its settings tools
# (ecwmidicfg.exe, ecwmidicfg-gui.exe).
# Build once per architecture: the installer expects ecwmidi_x64.dll and
# ecwmidi_x86.dll (ecwmidi_arm64.dll on ARM64) next to it on 64-bit Windows.

if(CMAKE_C_COMPILER_ARCHITECTURE_ID MATCHES "ARM64")
    set(ECWMIDI_ARCH arm64)
elseif(CMAKE_SIZEOF_VOID_P EQUAL 8)
    set(ECWMIDI_ARCH x64)
else()
    set(ECWMIDI_ARCH x86)
endif()

# The driver loads into any program, so it links the C runtime statically and
# needs no Visual C++ redistributable. It compiles the library sources itself
# rather than share the ecw target, which uses the default runtime.
set(ECW_LIB_SOURCES
    ../../lib/src/ecw.c ../../lib/src/ecw_voice.c ../../lib/src/ecw_synth.c ../../lib/src/ecw_fx.c)

add_library(ecwmidi SHARED ecwmidi.c wasapi_out.c ../../tools/audio_winmm.c ecwmidi.def ${ECW_LIB_SOURCES})
target_include_directories(ecwmidi PRIVATE ../../lib/include ../../tools)
target_link_libraries(ecwmidi PRIVATE ole32 winmm advapi32)
target_compile_options(ecwmidi PRIVATE ${ECW_WARNINGS})
set_target_properties(ecwmidi PROPERTIES OUTPUT_NAME ecwmidi_${ECWMIDI_ARCH} PREFIX "")

# The settings tools: ecwmidicfg (command line) and ecwmidicfg-gui (dialog)
# share cfgcore.c.
add_executable(ecwmidicfg ecwmidicfg.c cfgcore.c ${ECW_LIB_SOURCES})
target_include_directories(ecwmidicfg PRIVATE ../../lib/include ../../tools)
target_link_libraries(ecwmidicfg PRIVATE winmm advapi32 shell32)
target_compile_options(ecwmidicfg PRIVATE ${ECW_WARNINGS})

add_executable(ecwmidicfg-gui WIN32 ecwmidicfg-gui.c cfgcore.c ecwmidicfg-gui.rc ${ECW_LIB_SOURCES})
target_include_directories(ecwmidicfg-gui PRIVATE ../../lib/include ../../tools)
target_link_libraries(ecwmidicfg-gui PRIVATE winmm advapi32 shell32 comctl32 comdlg32 user32 ole32)
target_compile_options(ecwmidicfg-gui PRIVATE ${ECW_WARNINGS})
set_source_files_properties(ecwmidicfg-gui.rc PROPERTIES
    OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/ecwmidicfg-gui.ico;${CMAKE_CURRENT_SOURCE_DIR}/ecwmidicfg-gui.manifest")
if(MSVC)
    # The manifest (visual styles, DPI awareness, asInvoker) is in the .rc file.
    target_link_options(ecwmidicfg-gui PRIVATE /MANIFEST:NO)
endif()

if(MSVC)
    set_property(TARGET ecwmidi ecwmidicfg ecwmidicfg-gui PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()
