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

add_executable(faceoff
  src/main.c
  src/video.c
  src/game.c
)

target_include_directories(faceoff PRIVATE src)
target_link_libraries(faceoff PRIVATE PkgConfig::SDL3)

if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(faceoff PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()

if(WIN32 AND CMAKE_BUILD_TYPE STREQUAL "Release")
  set_target_properties(faceoff PROPERTIES WIN32_EXECUTABLE ON)
endif()

# Copy SDL3.dll next to the exe so it runs from Explorer / VS Code without MSYS2 on PATH.
if(WIN32)
  find_file(SDL3_DLL SDL3.dll HINTS ${SDL3_PREFIX}/bin)
  if(SDL3_DLL)
    add_custom_command(TARGET faceoff POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different ${SDL3_DLL} $<TARGET_FILE_DIR:faceoff>)
  endif()
endif()
