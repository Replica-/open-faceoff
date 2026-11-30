cmake_minimum_required(VERSION 3.20)
project(faceoff LANGUAGES C)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type" FORCE)
endif()

find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL3 REQUIRED IMPORTED_TARGET sdl3)
pkg_check_modules(ADLMIDI REQUIRED IMPORTED_TARGET libADLMIDI) # mingw-w64-ucrt-x86_64-libadlmidi

add_executable(faceoff
  src/main.c
  src/video.c
  src/game.c
  src/intro.c
  src/exe.c
  src/font.c
  src/ui.c
  src/joystick.c
  src/teamsel.c
  src/league.c
  src/team_colors.c
  src/dsmem.c
  src/match.c
  src/match_sim.c
  src/match_ai.c
  src/match_players.c
  src/match_render.c
  src/match_fight.c
  src/match_shotcam.c
  src/match_hud.c
  src/match_frame.c
  src/lzhuf.c
  src/assets.c
  src/music.c
  src/sfx.c
  src/midi_file.c
  src/midi_adl.c
  src/midi_win.c
)

target_include_directories(faceoff PRIVATE src)
target_link_libraries(faceoff PRIVATE PkgConfig::SDL3 PkgConfig::ADLMIDI)
if(WIN32)
  target_link_libraries(faceoff PRIVATE winmm)
endif()

if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(faceoff PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()

if(WIN32 AND CMAKE_BUILD_TYPE STREQUAL "Release")
  set_target_properties(faceoff PROPERTIES WIN32_EXECUTABLE ON)
endif()

# Decoder test: `ctest --test-dir build/debug` (needs game/ and, for the full check, build/unpacked/
# from `python tools/unpack.py --all`).
enable_testing()
# Sound effect renderer: `sfx_wav ID OUT.wav` (ID 0..6, see src/sfx.h), for listening offline.
add_executable(sfx_wav tests/sfx_wav.c src/sfx.c src/dsmem.c src/exe.c src/lzhuf.c)
target_include_directories(sfx_wav PRIVATE src)
target_link_libraries(sfx_wav PRIVATE PkgConfig::SDL3)

add_executable(lzhuf_test tests/lzhuf_test.c src/lzhuf.c)
target_include_directories(lzhuf_test PRIVATE src)
target_link_libraries(lzhuf_test PRIVATE PkgConfig::SDL3)
add_test(NAME lzhuf COMMAND lzhuf_test ${CMAKE_SOURCE_DIR}/game ${CMAKE_SOURCE_DIR}/build/unpacked)

# Copy SDL3.dll next to the exe so it runs from Explorer / VS Code without MSYS2 on PATH.
if(WIN32)
  foreach(dll SDL3.dll libADLMIDI.dll libgcc_s_seh-1.dll libstdc++-6.dll libwinpthread-1.dll)
    string(MAKE_C_IDENTIFIER ${dll} var)
    find_file(DLL_${var} ${dll} HINTS ${SDL3_PREFIX}/bin NO_CACHE)
    if(DLL_${var})
      add_custom_command(TARGET faceoff POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${DLL_${var}} $<TARGET_FILE_DIR:faceoff>)
    endif()
  endforeach()
endif()
