add_library(romnezia_adel STATIC
  src/backend_registry.cpp
  src/efx/scva_efx_transition.cpp
  src/efx/scva_efx_transition_renderer.cpp
  src/efx/scva_complex_effects.cpp
  src/efx/scva_composite_preview.cpp
  src/efx/scva_enhancer.cpp
  src/efx/scva_modulation.cpp
  src/efx/scva_enhancer_mixer.cpp
  src/efx/scva_stereo_delay.cpp
  src/efx/scva_stereo_eq.cpp
  src/efx/scva_spectrum.cpp
  src/efx/scva_flanger.cpp
  src/midi_state.cpp
  src/model/patch_catalog.cpp
  src/rack_profile.cpp
  src/rom/native_rom.cpp
  src/rom/native_rom_backend.cpp
  src/rom/probe.cpp
  src/rom/sha256.cpp)
add_library(gehenna::adel ALIAS romnezia_adel)

set(ROMNEZIA_SC55_EVIDENCE_ROOT "" CACHE PATH
  "External complete SC-55 v1.21 ROM directory for native ADEL evidence tests")

set_target_properties(romnezia_adel PROPERTIES POSITION_INDEPENDENT_CODE ON)

target_include_directories(romnezia_adel PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)

target_link_libraries(romnezia_adel PUBLIC romnezia::project_options)

if(BUILD_TESTING)
  add_executable(romnezia_adel_contract_tests
    tests/unit/contract_tests.cpp)
  target_link_libraries(romnezia_adel_contract_tests PRIVATE gehenna::adel)
  add_test(NAME ROMnezia.ADEL.Contracts COMMAND romnezia_adel_contract_tests)

  add_executable(romnezia_adel_native_rom_tests
    tests/unit/native_rom_tests.cpp)
  target_link_libraries(romnezia_adel_native_rom_tests PRIVATE gehenna::adel)
  add_test(NAME ROMnezia.ADEL.NativeRom COMMAND romnezia_adel_native_rom_tests)
  if(ROMNEZIA_SC55_EVIDENCE_ROOT)
    set_tests_properties(ROMnezia.ADEL.NativeRom PROPERTIES
      ENVIRONMENT "ROMNEZIA_SC55_EVIDENCE_ROOT=${ROMNEZIA_SC55_EVIDENCE_ROOT}")
  endif()

  add_executable(romnezia_adel_enhancer_tests
    tests/unit/scva_enhancer_tests.cpp)
  target_link_libraries(romnezia_adel_enhancer_tests PRIVATE gehenna::adel)
  add_test(NAME ROMnezia.ADEL.SCVAEnhancer COMMAND romnezia_adel_enhancer_tests)

  add_executable(romnezia_adel_scva_complex_effects_tests
    tests/unit/scva_complex_effects_tests.cpp)
  target_link_libraries(romnezia_adel_scva_complex_effects_tests PRIVATE
    gehenna::adel)
  add_test(NAME ROMnezia.ADEL.SCVAComplexEffects
    COMMAND romnezia_adel_scva_complex_effects_tests)

  add_executable(romnezia_adel_scva_composite_preview_tests
    tests/unit/scva_composite_preview_tests.cpp)
  target_link_libraries(romnezia_adel_scva_composite_preview_tests PRIVATE
    gehenna::adel)
  add_test(NAME ROMnezia.ADEL.SCVA.CompositePreview
    COMMAND romnezia_adel_scva_composite_preview_tests)

  add_executable(romnezia_adel_stereo_eq_tests
    tests/unit/scva_stereo_eq_tests.cpp)
  target_link_libraries(romnezia_adel_stereo_eq_tests PRIVATE gehenna::adel)
  add_test(NAME ROMnezia.ADEL.SCVA.StereoEq
    COMMAND romnezia_adel_stereo_eq_tests)

  add_executable(romnezia_adel_enhancer_mixer_tests
    tests/unit/scva_enhancer_mixer_tests.cpp)
  target_link_libraries(romnezia_adel_enhancer_mixer_tests PRIVATE gehenna::adel)
  add_test(NAME ROMnezia.ADEL.SCVAEnhancerMixer
    COMMAND romnezia_adel_enhancer_mixer_tests)

  add_executable(romnezia_adel_efx_transition_tests
    tests/unit/scva_efx_transition_tests.cpp)
  target_link_libraries(romnezia_adel_efx_transition_tests PRIVATE gehenna::adel)
  add_test(NAME ROMnezia.ADEL.SCVAEfxTransition
    COMMAND romnezia_adel_efx_transition_tests)

  add_executable(romnezia_adel_efx_transition_renderer_tests
    tests/unit/scva_efx_transition_renderer_tests.cpp)
  target_link_libraries(romnezia_adel_efx_transition_renderer_tests PRIVATE
    gehenna::adel)
  add_test(NAME ROMnezia.ADEL.SCVAEfxTransitionRenderer
    COMMAND romnezia_adel_efx_transition_renderer_tests)

  add_executable(romnezia_adel_efx_history_tests
    tests/unit/scva_efx_history_tests.cpp)
  target_link_libraries(romnezia_adel_efx_history_tests PRIVATE gehenna::adel)
  add_test(NAME ROMnezia.ADEL.SCVAEfxHistory
    COMMAND romnezia_adel_efx_history_tests)

  add_executable(romnezia_adel_scva_flanger_history_tests
    tests/unit/scva_flanger_history_tests.cpp)
  target_link_libraries(romnezia_adel_scva_flanger_history_tests PRIVATE
    gehenna::adel)
  add_test(NAME ROMnezia.ADEL.SCVA.FlangerHistory
    COMMAND romnezia_adel_scva_flanger_history_tests)

  add_executable(romnezia_adel_scva_3d_manual_tests
    tests/unit/scva_3d_manual_tests.cpp)
  target_link_libraries(romnezia_adel_scva_3d_manual_tests PRIVATE
    gehenna::adel)
  add_test(NAME ROMnezia.ADEL.SCVA.3DManual
    COMMAND romnezia_adel_scva_3d_manual_tests)
endif()
