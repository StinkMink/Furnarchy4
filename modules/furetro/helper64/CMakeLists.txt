# furetro-helper64.exe: the hidden 64-bit helper that runs 64-bit libretro cores for Furetro. Build with a 64-bit toolchain (see tools/build-helper64.sh).
cmake_minimum_required(VERSION 3.16)
project(furetro_helper64 CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_executable(furetro-helper64 WIN32 helper.cpp)
target_compile_definitions(furetro-helper64 PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
target_include_directories(furetro-helper64 PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../sdk)  # furn/sys_load.hpp
target_link_libraries(furetro-helper64 PRIVATE winmm gdi32 user32 dxguid ${FURETRO_EXTRA_LIBS})  # FURETRO_EXTRA_LIBS: the C++ runtime for toolchains that need it listed

# the helper's own thread runs the core's save-state calls when the core has a hardware renderer: give it the same 32 MB stack the in-process host uses
if(NOT MSVC)
  target_link_options(furetro-helper64 PRIVATE -Wl,--stack,33554432)
else()
  target_link_options(furetro-helper64 PRIVATE /STACK:33554432)
endif()
