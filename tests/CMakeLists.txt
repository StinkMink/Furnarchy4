add_library(furn_test_main STATIC test_main.cpp)
target_include_directories(furn_test_main PUBLIC ${CMAKE_SOURCE_DIR}/third_party/doctest)

add_executable(furn_tests
  test_basics.cpp
  test_pipeline.cpp
  test_net_proxy.cpp
  test_protocol.cpp
  test_modules.cpp
  test_client_profile.cpp
  test_x86.cpp
  test_wire_skin.cpp
  test_idlehands.cpp
  test_amp.cpp
  test_character.cpp
  test_fox.cpp
  test_spice.cpp
  test_chatty.cpp
  test_parlor.cpp
  test_diceoffate.cpp
  test_newmods.cpp
  test_embed.cpp
  test_autoresp.cpp
  test_toaster.cpp
  test_quirky.cpp
  test_games.cpp
  test_scripts.cpp
  test_director.cpp
  test_ferretgatchi.cpp
  test_fuzz.cpp
  ../modules/autoresponder/idle_logic.cpp)
target_link_libraries(furn_tests PRIVATE furn_core furn_test_main)
target_include_directories(furn_tests PRIVATE ../modules/chatty ../modules/chatlog ../modules/translate ../modules/amp ../modules/dreambot ../modules/autoresponder ../modules/toaster ../modules/furetro ../modules/director ../modules/quirky ../modules/ferretgatchi)
target_compile_definitions(furn_tests PRIVATE
  FURN_GATCHI_ART_DIR="${CMAKE_SOURCE_DIR}/modules/ferretgatchi"
  FURN_TEST_DATA_DIR="${CMAKE_SOURCE_DIR}/data/memlocs")
furn_enable_warnings(furn_tests)

include(CTest)
add_test(NAME furn_tests COMMAND furn_tests)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
  add_test(NAME x86_stub_execution
           COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/x86_exec/run.sh ${CMAKE_CURRENT_BINARY_DIR}/x86exec)
  set_tests_properties(x86_stub_execution PROPERTIES SKIP_RETURN_CODE 77)
endif()

