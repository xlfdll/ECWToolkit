cmake_minimum_required(VERSION 3.15)
project(ECWToolkit LANGUAGES C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)

if(MSVC)
    set(ECW_WARNINGS /W4)
else()
    set(ECW_WARNINGS -Wall -Wextra -pedantic)
endif()

add_subdirectory(lib)

add_executable(ecwtool tools/ecwtool.c)
target_link_libraries(ecwtool PRIVATE ecw)
target_compile_options(ecwtool PRIVATE ${ECW_WARNINGS})

add_executable(ecwrender tools/ecwrender.c tools/smf.c)
target_link_libraries(ecwrender PRIVATE ecw)
target_compile_options(ecwrender PRIVATE ${ECW_WARNINGS})

# Real-time player: WinMM on Windows, ALSA on Linux when found; elsewhere
# it can only write raw PCM to stdout (-o -).
add_executable(ecwplay tools/ecwplay.c tools/smf.c)
target_link_libraries(ecwplay PRIVATE ecw)
target_compile_options(ecwplay PRIVATE ${ECW_WARNINGS})
if(WIN32)
    target_sources(ecwplay PRIVATE tools/audio_winmm.c tools/midiin_winmm.c)
    target_link_libraries(ecwplay PRIVATE winmm)
else()
    find_package(ALSA)
    if(ALSA_FOUND)
        target_sources(ecwplay PRIVATE tools/audio_alsa.c)
        target_link_libraries(ecwplay PRIVATE ALSA::ALSA)
    else()
        target_sources(ecwplay PRIVATE tools/audio_none.c)
    endif()
    target_sources(ecwplay PRIVATE tools/midiin_posix.c)
endif()

if(WIN32)
    add_subdirectory(drivers/windows)
endif()

# Standalone C89 tool, independent of lib/
add_executable(ecwconvert tools/ecwconvert.c)
target_compile_options(ecwconvert PRIVATE ${ECW_WARNINGS})
