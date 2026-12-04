add_library(romnezia_adel_sc88 STATIC
  src/sc88_backend.cpp
  src/sc88_control_rom.cpp
  src/sc88_dry_articulation.cpp
  src/sc88_pitch.cpp
  src/sc88_realtime.cpp
  src/sc88_dry_voice.cpp
  src/sc88_wave_rom.cpp
  src/sccore_reference.cpp)
add_library(gehenna::adel_sc88 ALIAS romnezia_adel_sc88)

target_include_directories(romnezia_adel_sc88 PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_link_libraries(romnezia_adel_sc88 PUBLIC gehenna::adel)

if(BUILD_TESTING)
  add_executable(romnezia_sc88_backend_tests tests/sc88_backend_tests.cpp)
  target_link_libraries(romnezia_sc88_backend_tests PRIVATE gehenna::adel_sc88)
  add_test(NAME ROMnezia.ADEL.SC88Backend COMMAND romnezia_sc88_backend_tests)
endif()
