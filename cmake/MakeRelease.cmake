# Assembles a ready-to-run Furnarchy 4 folder from a finished build.
#   cmake -DBIN=<folder holding furnarchy4.exe> -DSRC=<source root> -DOUT=<new folder> -P cmake/MakeRelease.cmake
# (the "release" build target runs exactly this)
foreach(v BIN SRC OUT)
  if(NOT DEFINED ${v})
    message(FATAL_ERROR "MakeRelease.cmake needs -D${v}=...")
  endif()
endforeach()

file(REMOVE_RECURSE "${OUT}")
file(MAKE_DIRECTORY "${OUT}/docs" "${OUT}/modules")

file(COPY "${SRC}/data/package/launch.ini" DESTINATION "${OUT}")
file(COPY "${SRC}/data/skins/" DESTINATION "${OUT}/skin")
file(COPY "${SRC}/data/memlocs/" DESTINATION "${OUT}/memlocs")
file(COPY "${SRC}/docs/SKINS.md" DESTINATION "${OUT}/docs")
file(COPY "${SRC}/data/release/" DESTINATION "${OUT}")          # widget skin, Amp settings, scripts
file(REMOVE "${OUT}/README.txt")

foreach(f furnarchy4.exe furnarchy4-embed.exe furn4.dll curses.exe)
  if(EXISTS "${BIN}/${f}")
    file(COPY "${BIN}/${f}" DESTINATION "${OUT}")
  endif()
endforeach()

file(GLOB mods LIST_DIRECTORIES true RELATIVE "${SRC}/modules" "${SRC}/modules/*")
foreach(m ${mods})
  if(EXISTS "${BIN}/modules/${m}/${m}.dll")
    file(COPY "${BIN}/modules/${m}/" DESTINATION "${OUT}/modules/${m}")   # dll plus the module's data files
    file(GLOB old "${OUT}/modules/${m}/*.tga")
    if(old)
      file(REMOVE ${old})
    endif()
    file(GLOB art "${SRC}/modules/${m}/*.tga")                                # icons and manifest come from the source
    file(COPY "${SRC}/modules/${m}/module.ini" ${art} DESTINATION "${OUT}/modules/${m}")
  endif()
endforeach()
message(STATUS "Release folder ready: ${OUT}")
