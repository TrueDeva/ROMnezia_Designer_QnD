add_library(romnezia_adel_vsc32 STATIC
  src/vsc32_backend.cpp
  src/vsc32_pitch.cpp
  src/vsc32_waveset.cpp)
add_library(gehenna::adel_vsc32 ALIAS romnezia_adel_vsc32)

target_include_directories(romnezia_adel_vsc32 PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_link_libraries(romnezia_adel_vsc32 PUBLIC
  gehenna::adel
  gehenna::adel_sc88)

if(BUILD_TESTING)
  add_executable(romnezia_vsc32_backend_tests tests/vsc32_backend_tests.cpp)
  target_link_libraries(romnezia_vsc32_backend_tests PRIVATE gehenna::adel_vsc32)
  add_test(NAME ROMnezia.ADEL.VSC32Backend COMMAND romnezia_vsc32_backend_tests)
endif()
