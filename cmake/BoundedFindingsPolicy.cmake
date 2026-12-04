# Local release verification: immutable numerical references and actual configured
# candidate values. Historical source receipts are not current-source lock files.
set(QND_BOUNDED_FINDINGS_CANDIDATES
  QND_ENABLE_SCVA_MEL_TVA_CANDIDATE
  QND_ENABLE_SCVA_MEL_TVA_TIMING_ONLY
  QND_ENABLE_SCVA_MEL_TVA_ENVELOPE_PATH_ONLY
  QND_ENABLE_SCVA_MEL_TVA_LEVELS_ONLY
  QND_ENABLE_SCVA_MEL_TVA_RELEASE_SCALE_ONLY
  QND_ENABLE_SCVA_PITCH_LFO_CANDIDATE
  QND_ENABLE_SCVA_TVF_ATTRIBUTION_BYPASS)

function(qnd_verify_bounded_reference_inputs root)
  get_filename_component(_root "${root}" ABSOLUTE)
  foreach(_input IN ITEMS
      "tests/reference/dmsynth/Vectors.h|ca156678de0509759628483aca7e529bffc2d2cfafffd26514b7d70a5ec4611b"
      "tests/reference/dmsynth/manifest.json|2984b241b83d24515af2af24ebfeabf6d028047ec5fa5afb1b57d774940bbf99"
      "docs/sc55-pitch-ceiling-native-2026-10-28.json|dc5bf36ca38e7bcf9304dbe732aa99f9a603136b9f90dbe654a535ab990e8f04"
      "docs/sc55-synthbass2-native-2026-10-28.json|896041274860679e7d920c7a3b26b60c21ac86c8403663b7f47b82d4b85943b6")
    string(REPLACE "|" ";" _parts "${_input}")
    list(GET _parts 0 _name)
    list(GET _parts 1 _expected)
    if(NOT EXISTS "${_root}/${_name}")
      message(FATAL_ERROR "Bounded findings reference missing: ${_name}")
    endif()
    if(NOT CMAKE_SCRIPT_MODE_FILE)
      set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_root}/${_name}")
    endif()
    file(SHA256 "${_root}/${_name}" _actual)
    if(NOT _actual STREQUAL _expected)
      message(FATAL_ERROR "Bounded findings reference changed; review its evidence identity: ${_name}")
    endif()
  endforeach()
endfunction()

if(CMAKE_SCRIPT_MODE_FILE STREQUAL CMAKE_CURRENT_LIST_FILE)
  if(NOT DEFINED QND_SOURCE_ROOT)
    message(FATAL_ERROR "QND_SOURCE_ROOT is required")
  endif()
  foreach(_candidate IN LISTS QND_BOUNDED_FINDINGS_CANDIDATES)
    if(NOT DEFINED ${_candidate})
      message(FATAL_ERROR "Missing configured candidate value: ${_candidate}")
    endif()
    if(${_candidate})
      message(FATAL_ERROR "Not admitted for the bounded release: ${_candidate}")
    endif()
  endforeach()
  qnd_verify_bounded_reference_inputs("${QND_SOURCE_ROOT}")
  message(STATUS "Bounded findings: references verified; all seven configured candidates OFF")
endif()
