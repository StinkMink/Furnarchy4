# furn4.dll (the in-process runtime)
# Vendored skin-script dependencies (GameMonkey script, TinyXML): old C++, built as C++14 without warnings.
file(GLOB GM_SOURCES ${CMAKE_SOURCE_DIR}/third_party/gm/*.cpp)
file(GLOB TINYXML_SOURCES ${CMAKE_SOURCE_DIR}/third_party/tinyxml/*.cpp)
add_library(furn_skin_vendor STATIC ${GM_SOURCES} ${TINYXML_SOURCES})
target_include_directories(furn_skin_vendor PUBLIC ${CMAKE_SOURCE_DIR}/third_party)
set_target_properties(furn_skin_vendor PROPERTIES CXX_STANDARD 14 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS ON)
target_compile_options(furn_skin_vendor PRIVATE -w -Wno-reserved-user-defined-literal -fno-strict-aliasing)

# Curses UI (character list/editor), shared by curses.exe and the in-client screen.
option(FURN_ENABLE_CURSES "Build the Curses character screen (curses.exe and the in-client window)" OFF)
if(FURN_ENABLE_CURSES)
  add_library(furn_curses_ui STATIC curses_window.cpp)
  target_link_libraries(furn_curses_ui PUBLIC furn_core comctl32 user32 gdi32 comdlg32 shell32 ole32)
  target_include_directories(furn_curses_ui PUBLIC .)
  target_compile_definitions(furn_curses_ui PUBLIC WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
  furn_enable_warnings(furn_curses_ui)
  set(FURN_CURSES_LIB furn_curses_ui)
else()
  set(FURN_CURSES_LIB "")
endif()

add_library(furn4 SHARED
  dllmain.cpp runtime.cpp skin_window.cpp fsml/fsml.cpp fsml/fsml_script.cpp fsml/skin_ini.cpp
  client_hooks.cpp script_engine.cpp map_hide.cpp player_menu.cpp render_toggle.cpp socket_hooks.cpp http_log.cpp iat.cpp win_util.cpp tray.cpp)
target_link_libraries(furn4 PRIVATE ${FURN_CURSES_LIB} furn_core furn_skin_vendor ws2_32 user32 gdi32 comctl32 winmm shell32 advapi32)
target_include_directories(furn4 PRIVATE . fsml ${CMAKE_SOURCE_DIR}/modules/sdk)
target_compile_definitions(furn4 PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
if(NOT FURN_ENABLE_CURSES)
  target_compile_definitions(furn4 PRIVATE FURN_NO_CURSES)
endif()
set_target_properties(furn4 PROPERTIES PREFIX "" OUTPUT_NAME "furn4")
furn_enable_warnings(furn4)

# The launcher shares the injector and helpers.
add_library(furn_win_common STATIC injector.cpp win_util.cpp)
target_link_libraries(furn_win_common PUBLIC furn_core)
target_include_directories(furn_win_common PUBLIC .)
target_compile_definitions(furn_win_common PUBLIC WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)

# Deploy memlocs next to the DLL.
add_custom_command(TARGET furn4 POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/data/memlocs $<TARGET_FILE_DIR:furn4>/memlocs)

# The vendored gm headers are noisy; keep warnings on for our own code only.
set_source_files_properties(fsml/fsml_script.cpp fsml/skin_ini.cpp script_engine.cpp PROPERTIES COMPILE_OPTIONS "-w;-Wno-reserved-user-defined-literal")

