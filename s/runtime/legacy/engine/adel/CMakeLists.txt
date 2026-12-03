add_library(romnezia_adel STATIC
  src/backend_registry.cpp
  src/midi_state.cpp
  src/model/patch_catalog.cpp
  src/rack_profile.cpp
  src/rom/probe.cpp
  src/rom/sha256.cpp)
add_library(gehenna::adel ALIAS romnezia_adel)

set_target_properties(romnezia_adel PROPERTIES POSITION_INDEPENDENT_CODE ON)

target_include_directories(romnezia_adel PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)

target_link_libraries(romnezia_adel PUBLIC romnezia::project_options)

if(BUILD_TESTING)
  add_executable(romnezia_adel_contract_tests
    tests/unit/contract_tests.cpp)
  target_include_directories(romnezia_adel_contract_tests PRIVATE
    ${PROJECT_SOURCE_DIR}/engine/backends/vsc32/include)
  target_link_libraries(romnezia_adel_contract_tests PRIVATE gehenna::adel)
  add_test(NAME ROMnezia.ADEL.Contracts COMMAND romnezia_adel_contract_tests)
endif()
