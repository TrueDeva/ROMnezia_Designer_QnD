cmake_minimum_required(VERSION 3.25)

# Source is immutable during the test. Small generated fixtures and child
# scripts belong only to the caller-provided disposable binary/output tree.
if(NOT DEFINED ROMNEZIA_ROOT OR NOT DEFINED ROMNEZIA_VERSION_TEST_OUTPUT)
  message(FATAL_ERROR "ROMNEZIA_ROOT and ROMNEZIA_VERSION_TEST_OUTPUT are required")
endif()
if(NOT IS_ABSOLUTE "${ROMNEZIA_VERSION_TEST_OUTPUT}")
  message(FATAL_ERROR "Version-policy test output must be an absolute path")
endif()
cmake_path(NORMAL_PATH ROMNEZIA_ROOT OUTPUT_VARIABLE _version_source_root)
cmake_path(NORMAL_PATH ROMNEZIA_VERSION_TEST_OUTPUT OUTPUT_VARIABLE _version_output_root)
cmake_path(IS_PREFIX _version_source_root "${_version_output_root}" NORMALIZE _output_in_source)
if(_output_in_source)
  message(FATAL_ERROR "Version-policy generated fixtures must not be placed in the source tree")
endif()
set(_version_module "${ROMNEZIA_ROOT}/cmake/ProductVersion.cmake")
if(NOT EXISTS "${_version_module}")
  message(FATAL_ERROR "ProductVersion.cmake is missing")
endif()
file(MAKE_DIRECTORY "${_version_output_root}")
set(_version_child "${_version_output_root}/check-product-version.cmake")
file(WRITE "${_version_child}" [=[
cmake_minimum_required(VERSION 3.25)
include("${VERSION_MODULE}")
romnezia_load_product_version("${VERSION_FIXTURE}")

# Rejected-input cases must fail in the production loader itself. If it
# returns, exit successfully so the parent diagnoses unexpected acceptance;
# an unrelated expected-value assertion must never mask permissive validation.
if(NOT EXPECT_ACCEPT)
  message(STATUS "Production version loader accepted this fixture")
  return()
endif()
foreach(_field IN ITEMS
    PRODUCT_VERSION PRERELEASE RELEASE_STATUS SEMVER VERSION_LABEL STATE_SCHEMA_VERSION)
  set(_actual_name "ROMNEZIA_${_field}")
  set(_expected_name "EXPECT_${_field}")
  if(NOT DEFINED ${_actual_name})
    message(FATAL_ERROR "Production loader did not publish ${_actual_name}")
  endif()
  if(NOT "${${_actual_name}}" STREQUAL "${${_expected_name}}")
    message(FATAL_ERROR
      "${_actual_name}: expected '${${_expected_name}}', got '${${_actual_name}}'")
  endif()
endforeach()
]=])

set(_version_valid_count 0)
set(_version_invalid_count 0)
function(_version_case name core prerelease status label accept)
  set(_fixture "${_version_output_root}/${name}.json")
  file(WRITE "${_fixture}"
    "{\n"
    "  \"schema_version\": 1,\n"
    "  \"product_version\": \"${core}\",\n"
    "  \"prerelease\": \"${prerelease}\",\n"
    "  \"release_status\": \"${status}\",\n"
    "  \"milestone\": \"version-policy-synthetic-fixture\",\n"
    "  \"state_schema_version\": 1,\n"
    "  \"adel_api_epoch\": 0\n"
    "}\n")
  set(_semver "${core}")
  if(NOT prerelease STREQUAL "")
    string(APPEND _semver "-${prerelease}")
  endif()
  execute_process(
    COMMAND "${CMAKE_COMMAND}"
      "-DVERSION_MODULE=${_version_module}"
      "-DVERSION_FIXTURE=${_fixture}"
      "-DEXPECT_ACCEPT=${accept}"
      "-DEXPECT_PRODUCT_VERSION=${core}"
      "-DEXPECT_PRERELEASE=${prerelease}"
      "-DEXPECT_RELEASE_STATUS=${status}"
      "-DEXPECT_SEMVER=${_semver}"
      "-DEXPECT_VERSION_LABEL=${label}"
      "-DEXPECT_STATE_SCHEMA_VERSION=1"
      -P "${_version_child}"
    RESULT_VARIABLE _result
    OUTPUT_VARIABLE _stdout
    ERROR_VARIABLE _stderr
    TIMEOUT 15)
  if(accept)
    if(NOT _result STREQUAL "0")
      message(FATAL_ERROR
        "Valid version fixture '${name}' failed (${_result}):\n${_stdout}\n${_stderr}")
    endif()
    math(EXPR _next_count "${_version_valid_count}+1")
    set(_version_valid_count "${_next_count}" PARENT_SCOPE)
  else()
    if(_result STREQUAL "0")
      message(FATAL_ERROR "Invalid version fixture '${name}' was accepted:\n${_stdout}")
    endif()
    if(NOT _result MATCHES "^[1-9][0-9]*$")
      message(FATAL_ERROR
        "Invalid fixture '${name}' did not terminate with a validation failure (${_result})")
    endif()
    math(EXPR _next_count "${_version_invalid_count}+1")
    set(_version_invalid_count "${_next_count}" PARENT_SCOPE)
  endif()
endfunction()

# Development labels use lowercase v and the numeric core. Stable labels use
# uppercase V and omit a zero patch. Prereleases remain part of SemVer.
_version_case(alpha "0.4.0" "alpha.1" alpha "v0.4.0" TRUE)
_version_case(alpha_patch "0.4.12" "alpha.12" alpha "v0.4.12" TRUE)
_version_case(beta "0.8.0" "beta.2" beta "v0.8.0" TRUE)
_version_case(release_candidate "0.9.0" "rc.1" rc "v0.9.0" TRUE)
_version_case(development_empty "0.1.0" "" development "v0.1.0" TRUE)
_version_case(development_numbered "0.1.0" "dev.2" development "v0.1.0" TRUE)
_version_case(zero_core "0.0.0" "dev.1" development "v0.0.0" TRUE)
_version_case(alpha_empty "0.4.0" "" alpha "v0.4.0" TRUE)
_version_case(beta_empty "0.8.0" "" beta "v0.8.0" TRUE)
_version_case(rc_empty "0.9.0" "" rc "v0.9.0" TRUE)
_version_case(qnd_patch "0.4.1" "" alpha "v0.4.1" TRUE)
_version_case(stable_first "1.0.0" "" stable "V1.0" TRUE)
_version_case(stable_patch "1.2.3" "" stable "V1.2.3" TRUE)
_version_case(stable_future_major "2.0.0" "" stable "V2.0" TRUE)

_version_case(pre1_stable "0.1.0" "" stable "" FALSE)
_version_case(pre1_stable_prerelease "0.1.0" "alpha.1" stable "" FALSE)
_version_case(post1_development "1.0.0" "" development "" FALSE)
_version_case(post1_alpha "1.0.0" "alpha.1" alpha "" FALSE)
_version_case(post1_beta "1.0.0" "beta.1" beta "" FALSE)
_version_case(post1_rc "1.0.0" "rc.1" rc "" FALSE)
_version_case(post1_stable_prerelease "1.0.0" "alpha.1" stable "" FALSE)
_version_case(future_major_prerelease "2.0.0" "dev.1" development "" FALSE)
_version_case(alpha_beta_mismatch "0.4.0" "beta.1" alpha "" FALSE)
_version_case(beta_alpha_mismatch "0.8.0" "alpha.1" beta "" FALSE)
_version_case(rc_dev_mismatch "0.9.0" "dev.1" rc "" FALSE)
_version_case(development_alpha_mismatch "0.1.0" "alpha.1" development "" FALSE)
_version_case(unknown_status "0.1.0" "dev.1" preview "" FALSE)
_version_case(unknown_prerelease "0.1.0" "preview.1" development "" FALSE)
_version_case(alpha_zero "0.4.0" "alpha.0" alpha "" FALSE)
_version_case(beta_zero "0.8.0" "beta.0" beta "" FALSE)
_version_case(rc_zero "0.9.0" "rc.0" rc "" FALSE)
_version_case(dev_zero "0.1.0" "dev.0" development "" FALSE)
_version_case(alpha_leading_zero "0.4.0" "alpha.01" alpha "" FALSE)
_version_case(dev_leading_zero "0.1.0" "dev.02" development "" FALSE)
_version_case(alpha_negative "0.4.0" "alpha.-1" alpha "" FALSE)
_version_case(alpha_case "0.4.0" "Alpha.1" alpha "" FALSE)
_version_case(alpha_bare "0.4.0" "alpha" alpha "" FALSE)
_version_case(alpha_extra_component "0.4.0" "alpha.1.2" alpha "" FALSE)
_version_case(alpha_build_metadata "0.4.0" "alpha.1+build" alpha "" FALSE)
_version_case(core_major_leading_zero "00.1.0" "dev.1" development "" FALSE)
_version_case(core_minor_leading_zero "0.01.0" "dev.1" development "" FALSE)
_version_case(core_patch_leading_zero "0.1.00" "dev.1" development "" FALSE)
_version_case(core_stable_leading_zero "01.0.0" "" stable "" FALSE)
_version_case(core_short "0.1" "dev.1" development "" FALSE)
_version_case(core_four_components "0.1.0.0" "dev.1" development "" FALSE)
_version_case(core_negative "-1.0.0" "" stable "" FALSE)
_version_case(core_inline_prerelease "0.1.0-alpha.1" "alpha.1" alpha "" FALSE)
_version_case(core_inline_build "0.1.0+build" "dev.1" development "" FALSE)
_version_case(core_whitespace " 0.1.0" "dev.1" development "" FALSE)
_version_case(core_empty "" "dev.1" development "" FALSE)

message(STATUS
  "Product-version policy passed: ${_version_valid_count} valid and ${_version_invalid_count} rejected fixtures")
