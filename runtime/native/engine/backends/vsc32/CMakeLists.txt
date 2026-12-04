# These reviewed tables are frozen data inputs. Materialize the generated C++
# include view in the binary tree without changing any input bytes.
set(_vsc32_native_table_names
  vsc32_native_program_map.inc
  vsc32_native_lookup_tables.inc
  vsc32_native_tva_tables.inc
  vsc32_native_lfo_tables.inc
  vsc32_native_lfo_period_table.inc
  vsc32_native_lfo_phase_table.inc
  vsc32_native_lfo_pitch_table.inc
  vsc32_native_tvf_base_tables.inc
  vsc32_native_tvf_gain_tables.inc)
set(_vsc32_native_table_sources)
set(_vsc32_generated_tables)
foreach(_vsc32_table IN LISTS _vsc32_native_table_names)
  set(_vsc32_table_source "data/native-tables/${_vsc32_table}")
  set(_vsc32_table_output "${CMAKE_CURRENT_BINARY_DIR}/generated/${_vsc32_table}")
  configure_file("${_vsc32_table_source}" "${_vsc32_table_output}" COPYONLY)
  list(APPEND _vsc32_native_table_sources "${_vsc32_table_source}")
  list(APPEND _vsc32_generated_tables "${_vsc32_table_output}")
endforeach()

add_library(romnezia_adel_vsc32 STATIC
  src/vsc32_backend.cpp
  src/vsc32_controllers.cpp
  src/vsc32_effects.cpp
  src/vsc32_realtime.cpp
  src/vsc32_voice.cpp
  src/vsc32_waveset.cpp
  src/adel_vsc32_backend.cpp
  ${_vsc32_generated_tables})
add_library(gehenna::adel_vsc32 ALIAS romnezia_adel_vsc32)
get_target_property(_vsc32_target_type romnezia_adel_vsc32 TYPE)
if(NOT _vsc32_target_type STREQUAL "STATIC_LIBRARY")
  message(FATAL_ERROR "VSC32 ADEL runtime must be a STATIC_LIBRARY")
endif()

# The ADEL runtime must remain a native static backend. VSC owner media is an
# input to probe()/prepare() only; no legacy DLL or OS loader may enter this
# target. Keep this guard at configure time so a future refactor cannot add a
# hidden runtime dependency accidentally.
set(_vsc32_runtime_sources
  src/vsc32_backend.cpp
  src/vsc32_controllers.cpp
  src/vsc32_effects.cpp
  src/vsc32_realtime.cpp
  src/vsc32_waveset.cpp
  src/vsc32_voice.cpp
  src/adel_vsc32_backend.cpp
  ${_vsc32_native_table_sources}
  include/gehenna/adel/backends/vsc32_backend.h
  include/gehenna/adel/backends/vsc32_controllers.h
  include/gehenna/adel/backends/vsc32_effects.h
  include/gehenna/adel/backends/vsc32_voice.h
  include/gehenna/adel/backends/vsc32_realtime.h
  include/gehenna/adel/backends/vsc32_waveset.h
  include/gehenna/adel/backends/adel_vsc32_backend.h)

foreach(_vsc32_source IN LISTS _vsc32_runtime_sources)
  file(READ "${CMAKE_CURRENT_SOURCE_DIR}/${_vsc32_source}" _vsc32_source_text)
  if(_vsc32_source_text MATCHES "LoadLibrary|GetProcAddress|dlopen|dlsym|vsc\\.dll|vscapi|VSC\\.VXD")
    message(FATAL_ERROR
      "VSC32 ADEL runtime source ${_vsc32_source} contains a forbidden DLL/loader dependency")
  endif()
endforeach()
unset(_vsc32_runtime_sources)
unset(_vsc32_source)
unset(_vsc32_source_text)
unset(_vsc32_target_type)
unset(_vsc32_native_table_names)
unset(_vsc32_native_table_sources)
unset(_vsc32_generated_tables)
unset(_vsc32_table)
unset(_vsc32_table_source)
unset(_vsc32_table_output)

target_include_directories(romnezia_adel_vsc32
  PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(romnezia_adel_vsc32 PUBLIC gehenna::adel)

if(BUILD_TESTING)
  add_executable(romnezia_vsc32_backend_tests tests/vsc32_backend_tests.cpp)
  target_link_libraries(romnezia_vsc32_backend_tests PRIVATE gehenna::adel_vsc32)
  add_test(NAME ROMnezia.ADEL.VSC32Backend COMMAND romnezia_vsc32_backend_tests)
  add_executable(romnezia_vsc32_envelope_fidelity_tests
    tests/vsc32_envelope_fidelity_tests.cpp)
  target_link_libraries(romnezia_vsc32_envelope_fidelity_tests PRIVATE
    gehenna::adel_vsc32)
  add_test(NAME ROMnezia.ADEL.VSC32.EnvelopeFidelity
    COMMAND romnezia_vsc32_envelope_fidelity_tests)
  add_executable(romnezia_vsc32_control_fidelity_tests
    tests/vsc32_control_fidelity_tests.cpp)
  target_link_libraries(romnezia_vsc32_control_fidelity_tests PRIVATE
    gehenna::adel_vsc32)
  if(MSVC)
    # This differential harness keeps several synthetic prepared banks and
    # independent engines simultaneously. Give the TEST process enough stack;
    # production renderer allocation/layout and guest stack policy are unchanged.
    target_link_options(romnezia_vsc32_control_fidelity_tests PRIVATE /STACK:4194304)
    target_link_options(romnezia_vsc32_backend_tests PRIVATE /STACK:4194304)
  endif()
  add_test(NAME ROMnezia.ADEL.VSC32.ControlFidelity
    COMMAND romnezia_vsc32_control_fidelity_tests)
  add_executable(romnezia_vsc32_controller_producer_tests
    tests/vsc32_controller_producer_tests.cpp)
  target_link_libraries(romnezia_vsc32_controller_producer_tests PRIVATE
    gehenna::adel_vsc32)
  add_test(NAME ROMnezia.ADEL.VSC32.ControllerProducer
    COMMAND romnezia_vsc32_controller_producer_tests)
  add_executable(romnezia_vsc32_mapping_fidelity_tests
    tests/vsc32_mapping_fidelity_tests.cpp)
  target_link_libraries(romnezia_vsc32_mapping_fidelity_tests PRIVATE
    gehenna::adel_vsc32)
  add_test(NAME ROMnezia.ADEL.VSC32.MappingFidelity
    COMMAND romnezia_vsc32_mapping_fidelity_tests)
  set_tests_properties(ROMnezia.ADEL.VSC32.MappingFidelity PROPERTIES
    SKIP_RETURN_CODE 77)

  add_executable(romnezia_vsc32_c_backend_tests
    tests/adel_vsc32_c_backend_tests.c)
  set_target_properties(romnezia_vsc32_c_backend_tests PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF)
  target_link_libraries(romnezia_vsc32_c_backend_tests PRIVATE
    gehenna::adel_vsc32)
  add_test(NAME ROMnezia.ADEL.VSC32.CBackend
    COMMAND romnezia_vsc32_c_backend_tests)

  add_executable(romnezia_vsc32_c_oracle_tests
    tests/adel_vsc32_c_oracle_tests.cpp)
  if(MSVC)
    target_compile_definitions(romnezia_vsc32_c_oracle_tests PRIVATE
      _CRT_SECURE_NO_WARNINGS)
  endif()
  target_link_libraries(romnezia_vsc32_c_oracle_tests PRIVATE
    gehenna::adel_vsc32)
  add_test(NAME ROMnezia.ADEL.VSC32.CBackendOracle
    COMMAND romnezia_vsc32_c_oracle_tests)
  set_tests_properties(ROMnezia.ADEL.VSC32.CBackendOracle PROPERTIES
    SKIP_RETURN_CODE 77)
endif()
