cmake_minimum_required(VERSION 3.21)
project(furnarchy4 VERSION 4.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

option(FURN_BUILD_TESTS   "Build the portable unit tests"                     ON)
option(FURN_BUILD_WIN32   "Build the Windows layer (launcher, DLL, modules)"  ${WIN32})
option(FURN_WARNINGS_AS_ERRORS "Treat warnings as errors"                     OFF)

include(cmake/Warnings.cmake)

# ---------------------------------------------------------------------------
# furn_core: portable, dependency-free logic. Builds and is tested on any OS.
# ---------------------------------------------------------------------------
add_library(furn_core STATIC
  core/src/crc32.cpp
  core/src/sha256.cpp
  core/src/module_verify.cpp
  core/src/ini.cpp
  core/src/text.cpp
  core/src/line_buffer.cpp
  core/src/pipeline.cpp
  core/src/net_proxy.cpp
  core/src/pe_image.cpp
  core/src/pe_embed.cpp
  core/src/signature.cpp
  core/src/client_profile.cpp
  core/src/module_registry.cpp
  core/src/protocol.cpp
  core/src/command_dispatcher.cpp
  core/src/wire.cpp
  core/src/desc_tags.cpp
  core/src/icon_bar.cpp
  core/src/tga.cpp
  core/src/world.cpp
  core/src/character.cpp
  core/src/fox.cpp
  core/src/furc_art.cpp
)
target_include_directories(furn_core PUBLIC core/include)
target_compile_features(furn_core PUBLIC cxx_std_20)
furn_enable_warnings(furn_core)

# Stable C ABI header for modules (header only).
add_library(furn_module_api INTERFACE)
target_include_directories(furn_module_api INTERFACE core/include modules/sdk)

if(FURN_BUILD_TESTS AND EXISTS "${CMAKE_SOURCE_DIR}/tests/CMakeLists.txt")
  enable_testing()
  add_subdirectory(tests)
endif()

if(FURN_BUILD_WIN32)
  if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR
      "Furcadia is a 32-bit process; configure with a 32-bit toolchain "
      "(e.g. -A Win32 or the msvc-x86 / clang-x86 presets).")
  endif()
  add_subdirectory(platform/win32)
  add_subdirectory(launcher)
  add_subdirectory(modules)

  # Build everything first, then "cmake --build <dir> --target release" assembles a ready-to-run folder: <dir>/release
  add_custom_target(release
    COMMAND ${CMAKE_COMMAND} "-DBIN=$<TARGET_FILE_DIR:furn4>" "-DSRC=${CMAKE_SOURCE_DIR}" "-DOUT=${CMAKE_BINARY_DIR}/release"
            -P "${CMAKE_SOURCE_DIR}/cmake/MakeRelease.cmake"
    COMMENT "Assembling the release folder")
endif()
