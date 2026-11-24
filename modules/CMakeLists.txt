function(furn_module name)
  add_library(${name} MODULE ${ARGN})
  target_link_libraries(${name} PRIVATE furn_module_api user32 gdi32 msimg32 comdlg32)
  target_compile_features(${name} PRIVATE cxx_std_20)
  set_target_properties(${name} PROPERTIES PREFIX "" OUTPUT_NAME "${name}")
  furn_enable_warnings(${name})
endfunction()

set(C ${CMAKE_SOURCE_DIR}/core/src)
furn_module(amp amp/amp.cpp ${C}/text.cpp ${C}/wire.cpp ${C}/protocol.cpp)
target_link_libraries(amp PRIVATE user32 gdi32 advapi32 comdlg32 ws2_32 winhttp crypt32)
furn_module(diceoffate diceoffate/diceoffate.cpp)
furn_module(chatty chatty/chatty.cpp ${C}/text.cpp ${C}/wire.cpp ${C}/protocol.cpp)
target_link_libraries(chatty PRIVATE user32 gdi32 comctl32 comdlg32 shell32)
furn_module(parlor parlor/parlor.cpp ${C}/text.cpp ${C}/wire.cpp ${C}/protocol.cpp)
target_link_libraries(parlor PRIVATE user32 gdi32 comdlg32 shell32)
furn_module(outfits outfits/outfits.cpp ${C}/text.cpp)
target_link_libraries(outfits PRIVATE shell32)
furn_module(chatlog chatlog/chatlog.cpp ${C}/text.cpp ${C}/wire.cpp ${C}/protocol.cpp)
target_link_libraries(chatlog PRIVATE shell32)
furn_module(translate translate/translate.cpp ${C}/text.cpp ${C}/wire.cpp ${C}/protocol.cpp)
target_link_libraries(translate PRIVATE user32 gdi32 comctl32 winhttp crypt32)
furn_module(dreambot dreambot/dreambot.cpp ${C}/text.cpp ${C}/wire.cpp ${C}/protocol.cpp)
target_link_libraries(dreambot PRIVATE user32 gdi32 comctl32 shell32)
furn_module(dreamloc dreamloc/dreamloc.cpp ${C}/text.cpp ${C}/protocol.cpp)
target_link_libraries(dreamloc PRIVATE user32 gdi32 comctl32 comdlg32)
target_link_libraries(outfits PRIVATE user32 gdi32)
furn_module(autoresponder autoresponder/autoresponder.cpp autoresponder/idle_logic.cpp ${C}/text.cpp ${C}/wire.cpp ${C}/protocol.cpp)
furn_module(quirky quirky/quirky.cpp ${C}/text.cpp)
target_link_libraries(quirky PRIVATE user32 gdi32 shell32)
target_link_libraries(autoresponder PRIVATE user32 gdi32)
furn_module(toaster toaster/toaster.cpp ${C}/text.cpp ${C}/protocol.cpp)
furn_module(director director/director.cpp ${C}/text.cpp)
target_link_libraries(director PRIVATE user32 gdi32 comctl32 shell32)
target_include_directories(director PRIVATE director)
furn_module(ferretgatchi ferretgatchi/ferretgatchi.cpp)
target_link_libraries(ferretgatchi PRIVATE user32 gdi32 ole32 shell32)
target_include_directories(ferretgatchi PRIVATE ferretgatchi ${CMAKE_SOURCE_DIR}/platform/win32)
add_custom_command(TARGET ferretgatchi POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:ferretgatchi>/modules/ferretgatchi
  COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/ferretgatchi/ferretgatchi.fga $<TARGET_FILE_DIR:ferretgatchi>/modules/ferretgatchi/ferretgatchi.fga)
if(WIN32)
  # The Doom engine (PureDOOM, GPL v2) lives in its own DLL so every game can load a fresh copy of it.
  add_library(doomcore SHARED furetro/doomcore/doomcore.c furetro/doomcore/engine.c)
  set_target_properties(doomcore PROPERTIES PREFIX "" OUTPUT_NAME "doomcore" C_STANDARD 99)
  target_compile_options(doomcore PRIVATE -w -O2)
  target_link_options(doomcore PRIVATE -static)

  # Wolfenstein 3D for the Furetro: Wolf4SDL (third_party/wolf4sdl) hosted in a DLL. It needs SDL2 and SDL2_mixer built as static
  # libraries (tools/build_wolfdeps.sh); pass -DFURN_WOLF_DEPS=<that directory>. Without it the overlay simply has no Wolfenstein.
  set(FURN_WOLF_DEPS "" CACHE PATH "Directory made by tools/build_wolfdeps.sh (SDL2 + SDL2_mixer, static)")
  if(FURN_WOLF_DEPS AND EXISTS ${FURN_WOLF_DEPS}/sdl-build/libSDL2.a)
    file(GLOB WOLF_SRCS ${CMAKE_SOURCE_DIR}/third_party/wolf4sdl/*.cpp ${CMAKE_SOURCE_DIR}/third_party/wolf4sdl/*.c)
    add_library(wolfcore SHARED ${WOLF_SRCS} ${CMAKE_CURRENT_SOURCE_DIR}/furetro/wolfcore/wolf_host.cpp)
    set_target_properties(wolfcore PROPERTIES PREFIX "" OUTPUT_NAME "wolfcore" CXX_STANDARD 17 CXX_EXTENSIONS ON)
    target_include_directories(wolfcore PRIVATE ${CMAKE_SOURCE_DIR}/third_party/wolf4sdl ${FURN_WOLF_DEPS}/inst/include/SDL2)
    target_compile_definitions(wolfcore PRIVATE SDL_MAIN_HANDLED ARTSEXTERN DEMOSEXTERN PLAYDEMOLIKEORIGINAL)
    target_compile_options(wolfcore PRIVATE -w -O2 $<$<COMPILE_LANGUAGE:CXX>:-include${CMAKE_CURRENT_SOURCE_DIR}/furetro/wolfcore/wolf_shim.h>)
    target_link_options(wolfcore PRIVATE -static -Wl,--kill-at)
    target_link_libraries(wolfcore PRIVATE ${FURN_WOLF_DEPS}/mix-build/libSDL2_mixer.a ${FURN_WOLF_DEPS}/sdl-build/libSDL2.a
      m kernel32 user32 gdi32 winmm imm32 ole32 oleaut32 version uuid advapi32 setupapi shell32)
  endif()
endif()
furn_module(furetro furetro/furetro.cpp ${C}/text.cpp ${C}/protocol.cpp ${C}/world.cpp ${C}/wire.cpp)
target_link_libraries(furetro PRIVATE user32 gdi32 comdlg32 winmm winhttp msimg32 shell32 ole32 windowscodecs uuid comctl32)
add_dependencies(furetro doomcore)
if(TARGET wolfcore)
  add_dependencies(furetro wolfcore)
endif()
add_custom_command(TARGET furetro POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:furetro>/modules/furetro
  COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:doomcore> $<TARGET_FILE_DIR:furetro>/modules/furetro/)
if(TARGET wolfcore)
  add_custom_command(TARGET furetro POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:wolfcore> $<TARGET_FILE_DIR:furetro>/modules/furetro/)
endif()

# Manifests are copied next to the DLLs so `modules/<name>/` is directly deployable.
foreach(m amp diceoffate chatty parlor outfits dreamloc chatlog translate dreambot autoresponder toaster furetro quirky director ferretgatchi)
  add_custom_command(TARGET ${m} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:${m}>/modules/${m}
    COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:${m}> $<TARGET_FILE_DIR:${m}>/modules/${m}/
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/${m}/module.ini $<TARGET_FILE_DIR:${m}>/modules/${m}/)
  if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/${m}/DISCORD-BOT-SETUP.txt)
    add_custom_command(TARGET ${m} POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/${m}/DISCORD-BOT-SETUP.txt $<TARGET_FILE_DIR:${m}>/modules/${m}/)
  endif()
  if(IS_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/${m}/trivia)
    add_custom_command(TARGET ${m} POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/${m}/trivia $<TARGET_FILE_DIR:${m}>/modules/${m}/trivia
      COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/${m}/words.txt $<TARGET_FILE_DIR:${m}>/modules/${m}/)
  endif()
  file(GLOB ICONS ${CMAKE_CURRENT_SOURCE_DIR}/${m}/*.tga)
  foreach(ic ${ICONS})
    add_custom_command(TARGET ${m} POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy ${ic} $<TARGET_FILE_DIR:${m}>/modules/${m}/)
  endforeach()
  if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/${m}/strings.txt)
    add_custom_command(TARGET ${m} POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/${m}/strings.txt $<TARGET_FILE_DIR:${m}>/modules/${m}/)
  endif()
endforeach()
