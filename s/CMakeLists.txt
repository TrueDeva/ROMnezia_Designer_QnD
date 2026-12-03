cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/ProductVersion.cmake")
romnezia_load_product_version("${CMAKE_CURRENT_SOURCE_DIR}/config/version.json")
project(ROMneziaDesignerQnD VERSION ${ROMNEZIA_PRODUCT_VERSION} LANGUAGES C CXX)

set(QND_MSVC_PATH_MAP_ROOT "" CACHE PATH
  "Common private root to remap in Windows MSVC Release objects")
if(QND_MSVC_PATH_MAP_ROOT)
  if(NOT WIN32 OR NOT CMAKE_C_COMPILER_ID STREQUAL "MSVC" OR
      NOT CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    message(FATAL_ERROR "QND_MSVC_PATH_MAP_ROOT requires the Windows MSVC toolchain.")
  endif()
  set(_qnd_map_root "${QND_MSVC_PATH_MAP_ROOT}")
  cmake_path(ABSOLUTE_PATH _qnd_map_root NORMALIZE)
  foreach(_qnd_directory IN ITEMS "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}")
    cmake_path(IS_PREFIX _qnd_map_root "${_qnd_directory}" NORMALIZE _qnd_in_map)
    if(NOT _qnd_in_map)
      message(FATAL_ERROR "The MSVC path mapping root must contain both source and build directories.")
    endif()
  endforeach()
  string(REPLACE "/" "\\" _qnd_map_root_native "${_qnd_map_root}")
  # MSVC requires deterministic mode and matches the literal separator spelling.
  # Scope this to Release C/C++ so development diagnostics and resource tools
  # retain their normal inputs.
  set(_qnd_map_release "$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>")
  add_compile_options(
    "$<${_qnd_map_release}:/experimental:deterministic>"
    "$<${_qnd_map_release}:/pathmap:${_qnd_map_root_native}=/qnd>"
    "$<${_qnd_map_release}:/pathmap:${_qnd_map_root}=/qnd>")
endif()

add_subdirectory(dsp)
if(MSVC)
  set_source_files_properties(src/BackendEffects.cpp PROPERTIES COMPILE_OPTIONS /fp:strict)
else()
  set_source_files_properties(src/BackendEffects.cpp PROPERTIES COMPILE_OPTIONS "-fno-fast-math;-ffp-contract=off")
endif()
set(QND_HOST_PLUGIN_NAME "ROMnezia QnD ${ROMNEZIA_VERSION_LABEL}")
message(STATUS "Designer QnD host name: ${QND_HOST_PLUGIN_NAME}")
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(QND_RESEARCH_ROOT "" CACHE PATH "Read-only VSC32 research checkout")
set(QND_NATIVE_ROOT "" CACHE PATH "Hash-pinned current native ADEL/VSC32 source; read-only")
set(QND_JUCE_ROOT "${QND_RESEARCH_ROOT}/third_party/juce" CACHE PATH "Pinned JUCE checkout")
set(QND_OWNER_MEDIA "" CACHE PATH "Local owner-supplied media folder (not bundled)")
option(QND_BUILD_STANDALONE "Build the local standalone instrument alongside the VST3" ON)
option(QND_EMBED_OWNER_MEDIA_DEFAULTS "Embed user-specific media fallbacks for local development" ON)
option(QND_ENABLE_MOODX_PSX "Include the privately reused MooD-X Console reverb" ON)
option(QND_VSC_STATIC_FALLBACKS "Include the native VSC program catalog and gain fallbacks" ON)
option(QND_VSC_OWNER_VOICE_TABLES "Require verified owner data for native VSC voice and system tables" OFF)
option(QND_ENABLE_MU10_EVIDENCE_BACKEND
  "Enable the offline exact-ROM preparation and candidate inspection path" OFF)
option(QND_ENABLE_MU10_OBOE_BACKEND
  "Enable the bounded MU-10 program-68 Oboe MAME software-reference renderer" OFF)
option(QND_BUILD_ENV90_TVA_SLICE "Build the isolated Env90 TVA implementation; no playback replacement" OFF)
set(QND_ENV90_SOURCE_ROOT "" CACHE PATH "Read-only exact Env90 pure evaluator source")
set(QND_MU10_BACKEND_ROOT "" CACHE PATH
  "Read-only source folder containing the ADEL MU-10 evidence backend")
set(QND_MU10_EXPERIMENTAL_ROOT "" CACHE PATH
  "Read-only source folder containing the opt-in MU-10 software-reference renderer")
set(QND_MU10_COMPONENT_ROOT "" CACHE PATH
  "Read-only canonical source root containing the MU-10 C582-to-row candidate")
set(QND_MU10_EVIDENCE_ROOT "" CACHE PATH
  "Optional read-only external MU-10 ROM folder for its focused integration test")
set(QND_MU10_THRESHOLD_DELTA_OUTPUT_ROOT
  "" CACHE PATH
  "Read-only registered output root containing the MU-10 threshold-delta probe and classification")
set(QND_OWNER_ASSETS "" CACHE PATH "Local ROMnezia Assets folder (not bundled)")
set(_qnd_default_manual
  "${CMAKE_CURRENT_SOURCE_DIR}/../../90_Outputs/02_Designer_QnD/manual-v${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}.0/output/pdf/ROMnezia-QnD-${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}-User-Manual.pdf")
if(NOT EXISTS "${_qnd_default_manual}")
  set(_qnd_default_manual "")
endif()
set(QND_USER_MANUAL_PDF "${_qnd_default_manual}" CACHE FILEPATH "User manual PDF to embed in About")
set(QND_BRAND_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/assets/brand" CACHE PATH
  "Local approved artwork; unresolved historical glyph artwork is not published")
option(QND_ENABLE_HISTORICAL_GLYPH_ARTWORK "Use the approved local seal and historical chevrons" ON)
option(QND_ENABLE_MASTER_SEAL_ARTWORK "Show the approved local Master seal" ${QND_ENABLE_HISTORICAL_GLYPH_ARTWORK})
option(QND_ENABLE_SUPPLIED_COIN_ARTWORK "Include the supplied coin and portrait on About" ON)
set(_qnd_brand_files)
set(_qnd_coin_resources)
if(QND_ENABLE_SUPPLIED_COIN_ARTWORK)
  set(_qnd_brand_files gehenna-coin.png creator-coin.png)
  foreach(_coin_file IN LISTS _qnd_brand_files)
    list(APPEND _qnd_coin_resources "${QND_BRAND_ROOT}/${_coin_file}")
  endforeach()
endif()
set(_qnd_seal_resources)
set(_qnd_icon_args)
if(QND_ENABLE_HISTORICAL_GLYPH_ARTWORK)
  list(APPEND _qnd_brand_files archive-seal.svg archive-seal-512.png archive-seal-32.png)
  if(WIN32)
    list(APPEND _qnd_brand_files archive-seal.ico)
  endif()
  set(_qnd_seal_resources
    "${QND_BRAND_ROOT}/archive-seal.svg")
  set(_qnd_icon_args
    ICON_BIG "${CMAKE_CURRENT_BINARY_DIR}/brand/archive-seal-512.png"
    ICON_SMALL "${CMAKE_CURRENT_BINARY_DIR}/brand/archive-seal-32.png")
endif()
if(QND_ENABLE_MASTER_SEAL_ARTWORK)
  list(APPEND _qnd_brand_files master-round-seal.png master-round-icon.png)
  set(_qnd_icon_args ICON_BIG "${QND_BRAND_ROOT}/master-round-icon.png")
  list(APPEND _qnd_seal_resources "${QND_BRAND_ROOT}/master-round-seal.png")
endif()
foreach(_brand_file IN LISTS _qnd_brand_files)
  if(NOT EXISTS "${QND_BRAND_ROOT}/${_brand_file}")
    message(FATAL_ERROR "Set QND_BRAND_ROOT to the approved local artwork folder; missing ${_brand_file}")
  endif()
endforeach()
set(QND_OWNER_VSC_MODULE "" CACHE FILEPATH "Exact local VSC.vxd (read as mapping data, never executed)")
set(QND_OWNER_SC55 "" CACHE PATH "Local exact SC-55 v1.21 owner media")
if(NOT EXISTS "${QND_RESEARCH_ROOT}/engine/backends/vsc32/CMakeLists.txt")
  message(FATAL_ERROR "Set QND_RESEARCH_ROOT to the pinned read-only vsc32-pitch-fix checkout.")
endif()
add_library(qnd_project_options INTERFACE)
add_library(romnezia::project_options ALIAS qnd_project_options)
if(MSVC)
  target_compile_options(qnd_project_options INTERFACE /utf-8 /bigobj)
endif()
# Only libraries, never another lane's tests or generated files.
set(BUILD_TESTING OFF)
add_subdirectory("${QND_RESEARCH_ROOT}/engine/adel" dependencies/adel EXCLUDE_FROM_ALL)
add_subdirectory("${QND_RESEARCH_ROOT}/engine/backends/sc88" dependencies/sc88 EXCLUDE_FROM_ALL)
add_subdirectory("${QND_RESEARCH_ROOT}/engine/backends/vsc32" dependencies/vsc32 EXCLUDE_FROM_ALL)
add_subdirectory("${QND_RESEARCH_ROOT}/engine/backends/gm98" dependencies/gm98 EXCLUDE_FROM_ALL)
set(libmt32emu_SHARED OFF CACHE BOOL "" FORCE)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(QND_NATIVE_VSC_DIR "${CMAKE_CURRENT_BINARY_DIR}/dependencies/qnd-native-vsc32")
set(_qnd_native_vsc_build_dir "dependencies/native-vsc32")
set(_qnd_native_vsc_options)
if(QND_VSC_OWNER_VOICE_TABLES)
  string(APPEND QND_NATIVE_VSC_DIR "-owner-voice-tables")
  string(APPEND _qnd_native_vsc_build_dir "-owner-voice-tables")
  list(APPEND _qnd_native_vsc_options --owner-voice-tables)
elseif(NOT QND_VSC_STATIC_FALLBACKS)
  string(APPEND QND_NATIVE_VSC_DIR "-without-shadowed-tables")
  string(APPEND _qnd_native_vsc_build_dir "-without-shadowed-tables")
  list(APPEND _qnd_native_vsc_options --without-shadowed-tables)
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/scripts/Prepare-NativeVsc.py"
  "${CMAKE_CURRENT_SOURCE_DIR}/scripts/Prepare-NativeVscGenerated.py"
  "${CMAKE_CURRENT_SOURCE_DIR}/scripts/Prepare-NativeVscDriverTables.py"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/NativeVscSnapshotPadding.inc"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/NativeVscDriverSystemTables.h"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/NativeVscDriverVoiceTables.h")
execute_process(COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/Prepare-NativeVsc.py"
  "${QND_NATIVE_ROOT}" "${QND_NATIVE_VSC_DIR}" ${_qnd_native_vsc_options} COMMAND_ERROR_IS_FATAL ANY)
add_subdirectory("${QND_NATIVE_VSC_DIR}/adel" dependencies/native-adel EXCLUDE_FROM_ALL)
add_subdirectory("${QND_NATIVE_VSC_DIR}/vsc32" "${_qnd_native_vsc_build_dir}" EXCLUDE_FROM_ALL)
target_include_directories(qnd_native_vsc32 PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
set(QND_VIRTUAL_MAP "${CMAKE_CURRENT_SOURCE_DIR}/config/virtual-bank-factory-v1.json")
set(QND_VIRTUAL_PREPARE "${CMAKE_CURRENT_SOURCE_DIR}/scripts/Prepare-VirtualRuntime.py")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${QND_VIRTUAL_MAP}" "${QND_VIRTUAL_PREPARE}")
execute_process(COMMAND "${Python3_EXECUTABLE}" "${QND_VIRTUAL_PREPARE}" "${QND_VIRTUAL_MAP}"
  "${QND_NATIVE_VSC_DIR}/VirtualGeneratedMetadata.h" COMMAND_ERROR_IS_FATAL ANY)
set(QND_VIRTUAL_FULL_MAP "${CMAKE_CURRENT_SOURCE_DIR}/config/virtual-bank-full-v2.json")
set(QND_VIRTUAL_FULL_PREPARE "${CMAKE_CURRENT_SOURCE_DIR}/scripts/Prepare-VirtualFullRuntime.py")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
  "${QND_VIRTUAL_FULL_MAP}" "${QND_VIRTUAL_FULL_PREPARE}")
execute_process(COMMAND "${Python3_EXECUTABLE}" "${QND_VIRTUAL_FULL_PREPARE}" "${QND_VIRTUAL_FULL_MAP}"
  "${QND_NATIVE_VSC_DIR}/VirtualFullGeneratedMetadata.h" COMMAND_ERROR_IS_FATAL ANY)
if(QND_ENABLE_MU10_EVIDENCE_BACKEND)
  add_library(qnd_mu10_threshold_source STATIC
    src/mu10/threshold_source.c)
  target_include_directories(qnd_mu10_threshold_source PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
  set_target_properties(qnd_mu10_threshold_source PROPERTIES
    C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
  add_library(qnd_mu10_wave_candidate STATIC
    src/mu10/wave_address_candidate.c)
  target_include_directories(qnd_mu10_wave_candidate PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
  set_target_properties(qnd_mu10_wave_candidate PROPERTIES
    C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
  add_library(qnd_mu10_rom_voice_data_candidate STATIC
    src/mu10/rom_voice_data_candidate.c)
  target_include_directories(qnd_mu10_rom_voice_data_candidate PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
  set_target_properties(qnd_mu10_rom_voice_data_candidate PROPERTIES
    C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
  if(NOT EXISTS "${QND_MU10_BACKEND_ROOT}/CMakeLists.txt")
    message(FATAL_ERROR
      "QND_ENABLE_MU10_EVIDENCE_BACKEND requires QND_MU10_BACKEND_ROOT to identify a read-only ADEL MU-10 backend source.")
  endif()
  set(QND_MU10_BACKEND_LOCK
    "${CMAKE_CURRENT_SOURCE_DIR}/config/mu10-evidence-backend-lock-v2.json")
  if(NOT EXISTS "${QND_MU10_BACKEND_LOCK}")
    message(FATAL_ERROR "Missing hash-bound experimental MU-10 backend source lock.")
  endif()
  file(READ "${QND_MU10_BACKEND_LOCK}" QND_MU10_BACKEND_LOCK_JSON)
  string(JSON _mu10_backend_lock_schema GET "${QND_MU10_BACKEND_LOCK_JSON}"
    schemaVersion)
  string(JSON _mu10_backend_source_disposition GET
    "${QND_MU10_BACKEND_LOCK_JSON}" sourceDisposition)
  string(JSON _mu10_backend_lock_root GET "${QND_MU10_BACKEND_LOCK_JSON}"
    rootRelativePath)
  string(JSON _mu10_backend_lock_commit GET "${QND_MU10_BACKEND_LOCK_JSON}"
    sourceCommit)
  string(JSON _mu10_backend_lock_adel_tree GET "${QND_MU10_BACKEND_LOCK_JSON}"
    sourceTreeObject)
  string(JSON _mu10_backend_lock_adel_scope GET "${QND_MU10_BACKEND_LOCK_JSON}"
    sourceTreeScope)
  if(NOT _mu10_backend_lock_schema EQUAL 2 OR
      NOT _mu10_backend_source_disposition STREQUAL
        "experimental-source-checkout-only")
    message(FATAL_ERROR "Unsupported MU-10 backend lock or source disposition.")
  endif()
  if(NOT _mu10_backend_lock_adel_scope STREQUAL "engine/adel")
    message(FATAL_ERROR "MU-10 ADEL dependency lock scope is not the reviewed source subtree.")
  endif()
  get_filename_component(_mu10_backend_source_root
    "${QND_MU10_BACKEND_ROOT}/../../.." ABSOLUTE)
  file(RELATIVE_PATH _mu10_backend_actual_root
    "${_mu10_backend_source_root}" "${QND_MU10_BACKEND_ROOT}")
  if(NOT _mu10_backend_actual_root STREQUAL _mu10_backend_lock_root)
    message(FATAL_ERROR
      "MU-10 backend source root differs from the reviewed experimental lock.")
  endif()
  execute_process(
    COMMAND git -C "${_mu10_backend_source_root}" rev-parse HEAD
    RESULT_VARIABLE _mu10_backend_git_status
    OUTPUT_VARIABLE _mu10_backend_actual_commit
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET)
  if(NOT _mu10_backend_git_status EQUAL 0)
    message(FATAL_ERROR
      "Unable to identify the experimental MU-10 source checkout.")
  endif()
  execute_process(
    COMMAND git -C "${_mu10_backend_source_root}" merge-base --is-ancestor
      "${_mu10_backend_lock_commit}" HEAD
    RESULT_VARIABLE _mu10_backend_ancestor_status
    ERROR_QUIET)
  if(NOT _mu10_backend_ancestor_status EQUAL 0)
    message(FATAL_ERROR
      "MU-10 source checkout does not descend from its locked baseline commit.")
  endif()
  execute_process(
    COMMAND git -C "${_mu10_backend_source_root}" rev-parse
      "HEAD:${_mu10_backend_lock_adel_scope}"
    RESULT_VARIABLE _mu10_backend_tree_status
    OUTPUT_VARIABLE _mu10_backend_actual_adel_tree
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET)
  if(NOT _mu10_backend_tree_status EQUAL 0 OR
      NOT _mu10_backend_actual_adel_tree STREQUAL _mu10_backend_lock_adel_tree)
    message(FATAL_ERROR
      "MU-10 ADEL dependency subtree differs from its reviewed source lock.")
  endif()
  execute_process(
    COMMAND git -C "${_mu10_backend_source_root}" diff --quiet HEAD --
      "${_mu10_backend_lock_adel_scope}"
    RESULT_VARIABLE _mu10_backend_adel_diff_status
    ERROR_QUIET)
  execute_process(
    COMMAND git -C "${_mu10_backend_source_root}" ls-files --others
      --exclude-standard -- "${_mu10_backend_lock_adel_scope}"
    RESULT_VARIABLE _mu10_backend_adel_untracked_status
    OUTPUT_VARIABLE _mu10_backend_adel_untracked
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET)
  if(NOT _mu10_backend_adel_diff_status EQUAL 0 OR
      NOT _mu10_backend_adel_untracked_status EQUAL 0 OR
      NOT _mu10_backend_adel_untracked STREQUAL "")
    message(FATAL_ERROR
      "MU-10 ADEL dependency subtree has local changes outside the reviewed lock.")
  endif()
  string(JSON _mu10_backend_artifact_count LENGTH
    "${QND_MU10_BACKEND_LOCK_JSON}" artifacts)
  if(NOT _mu10_backend_artifact_count EQUAL 6)
    message(FATAL_ERROR
      "Expected six locked experimental MU-10 backend artifacts; found ${_mu10_backend_artifact_count}.")
  endif()
  set(_mu10_backend_locked_paths)
  set(QND_MU10_BACKEND_INPUTS "${QND_MU10_BACKEND_LOCK}")
  foreach(_artifact_index RANGE 0 ${_mu10_backend_artifact_count})
    if(_artifact_index EQUAL _mu10_backend_artifact_count)
      break()
    endif()
    string(JSON _artifact_path GET "${QND_MU10_BACKEND_LOCK_JSON}"
      artifacts ${_artifact_index} path)
    string(JSON _artifact_size GET "${QND_MU10_BACKEND_LOCK_JSON}"
      artifacts ${_artifact_index} bytes)
    string(JSON _artifact_sha256 GET "${QND_MU10_BACKEND_LOCK_JSON}"
      artifacts ${_artifact_index} sha256)
    set(_artifact_file "${QND_MU10_BACKEND_ROOT}/${_artifact_path}")
    if(NOT EXISTS "${_artifact_file}")
      message(FATAL_ERROR "Missing locked MU-10 backend source artifact: ${_artifact_path}")
    endif()
    file(SIZE "${_artifact_file}" _actual_artifact_size)
    file(SHA256 "${_artifact_file}" _actual_artifact_sha256)
    if(NOT _actual_artifact_size EQUAL _artifact_size OR
        NOT _actual_artifact_sha256 STREQUAL _artifact_sha256)
      message(FATAL_ERROR
        "MU-10 backend source differs from its reviewed lock: ${_artifact_path}")
    endif()
    list(APPEND _mu10_backend_locked_paths "${_artifact_path}")
    list(APPEND QND_MU10_BACKEND_INPUTS "${_artifact_file}")
  endforeach()
  file(GLOB_RECURSE _mu10_backend_compile_inputs CONFIGURE_DEPENDS
    "${QND_MU10_BACKEND_ROOT}/CMakeLists.txt"
    "${QND_MU10_BACKEND_ROOT}/include/*"
    "${QND_MU10_BACKEND_ROOT}/src/*")
  foreach(_backend_input IN LISTS _mu10_backend_compile_inputs)
    file(RELATIVE_PATH _backend_input_relative
      "${QND_MU10_BACKEND_ROOT}" "${_backend_input}")
    list(FIND _mu10_backend_locked_paths "${_backend_input_relative}"
      _backend_input_lock_index)
    if(_backend_input_lock_index EQUAL -1)
      message(FATAL_ERROR
        "Unreviewed MU-10 backend build input is outside the experimental lock: ${_backend_input_relative}")
    endif()
  endforeach()
  list(APPEND QND_MU10_BACKEND_INPUTS ${_mu10_backend_compile_inputs})
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    ${QND_MU10_BACKEND_INPUTS})
  add_subdirectory("${QND_MU10_BACKEND_ROOT}" dependencies/mu10-evidence EXCLUDE_FROM_ALL)
  if(NOT EXISTS "${QND_MU10_COMPONENT_ROOT}/note_path_c582_candidate/CMakeLists.txt")
    message(FATAL_ERROR
      "QND_ENABLE_MU10_EVIDENCE_BACKEND requires QND_MU10_COMPONENT_ROOT to identify the hash-bound MU-10 C582-to-row candidate source.")
  endif()
  get_filename_component(QND_MU10_SOURCE_ROOT
    "${QND_MU10_COMPONENT_ROOT}/../../.." ABSOLUTE)
  set(QND_MU10_CANDIDATE_RECEIPT
    "${QND_MU10_SOURCE_ROOT}/research/manifests/runs/yamaha-mu10-native-note-path-c582-candidate-v1.json")
  if(NOT EXISTS "${QND_MU10_CANDIDATE_RECEIPT}")
    message(FATAL_ERROR "Missing sealed MU-10 C582 candidate evidence receipt.")
  endif()
  file(SHA256 "${QND_MU10_CANDIDATE_RECEIPT}" QND_MU10_CANDIDATE_RECEIPT_SHA256)
  if(NOT QND_MU10_CANDIDATE_RECEIPT_SHA256 STREQUAL
      "3ec848eba0cfd5b59f0b66887ba83db099dcf0add87c6940586123577230564a")
    message(FATAL_ERROR
      "MU-10 candidate receipt identity changed; review and explicitly refresh the QnD source lock.")
  endif()
  file(READ "${QND_MU10_CANDIDATE_RECEIPT}" QND_MU10_CANDIDATE_RECEIPT_JSON)
  string(JSON _mu10_artifact_count LENGTH "${QND_MU10_CANDIDATE_RECEIPT_JSON}" artifacts)
  set(_mu10_verified_artifact_count 0)
  set(_mu10_candidate_locked_inputs "${QND_MU10_CANDIDATE_RECEIPT}")
  foreach(_artifact_index RANGE 0 ${_mu10_artifact_count})
    if(_artifact_index EQUAL _mu10_artifact_count)
      break()
    endif()
    string(JSON _artifact_path GET "${QND_MU10_CANDIDATE_RECEIPT_JSON}"
      artifacts ${_artifact_index} path)
    if(_artifact_path MATCHES
        "^engine/backends/mu10/(note_path_c582_candidate|c582_table|note_path_candidate|note_config_lookup|note_config_candidate_gate|selector_threshold|selector_row_candidates)/")
      string(JSON _artifact_size GET "${QND_MU10_CANDIDATE_RECEIPT_JSON}"
        artifacts ${_artifact_index} bytes)
      string(JSON _artifact_sha256 GET "${QND_MU10_CANDIDATE_RECEIPT_JSON}"
        artifacts ${_artifact_index} sha256)
      set(_artifact_file "${QND_MU10_SOURCE_ROOT}/${_artifact_path}")
      if(NOT EXISTS "${_artifact_file}")
        message(FATAL_ERROR "Missing receipt-listed MU-10 source artifact: ${_artifact_path}")
      endif()
      file(SIZE "${_artifact_file}" _actual_artifact_size)
      file(SHA256 "${_artifact_file}" _actual_artifact_sha256)
      if(NOT _actual_artifact_size EQUAL _artifact_size OR
          NOT _actual_artifact_sha256 STREQUAL _artifact_sha256)
        message(FATAL_ERROR
          "MU-10 candidate source does not match its sealed receipt: ${_artifact_path}")
      endif()
      math(EXPR _mu10_verified_artifact_count "${_mu10_verified_artifact_count} + 1")
      list(APPEND _mu10_candidate_locked_inputs "${_artifact_file}")
    endif()
  endforeach()
  if(NOT _mu10_verified_artifact_count EQUAL 20)
    message(FATAL_ERROR
      "Expected 20 receipt-listed MU-10 candidate source artifacts; verified ${_mu10_verified_artifact_count}.")
  endif()
  set(QND_MU10_ROW_STAGE_LOCK
    "${CMAKE_CURRENT_SOURCE_DIR}/config/mu10-row-stage-component-lock-v1.json")
  if(NOT EXISTS "${QND_MU10_ROW_STAGE_LOCK}")
    message(FATAL_ERROR "Missing hash-bound MU-10 row-stage component lock.")
  endif()
  file(READ "${QND_MU10_ROW_STAGE_LOCK}" QND_MU10_ROW_STAGE_LOCK_JSON)
  string(JSON _mu10_row_stage_schema GET "${QND_MU10_ROW_STAGE_LOCK_JSON}"
    schemaVersion)
  string(JSON _mu10_row_stage_commit GET "${QND_MU10_ROW_STAGE_LOCK_JSON}"
    sourceCommit)
  string(JSON _mu10_row_stage_root GET "${QND_MU10_ROW_STAGE_LOCK_JSON}"
    rootRelativePath)
  if(NOT _mu10_row_stage_schema EQUAL 1 OR
      NOT _mu10_row_stage_commit STREQUAL _mu10_backend_lock_commit)
    message(FATAL_ERROR "MU-10 row-stage source identity does not match the approved experimental checkout.")
  endif()
  file(RELATIVE_PATH _mu10_row_stage_actual_root "${QND_MU10_SOURCE_ROOT}"
    "${QND_MU10_COMPONENT_ROOT}/selected_row_stage")
  if(NOT _mu10_row_stage_actual_root STREQUAL _mu10_row_stage_root)
    message(FATAL_ERROR "MU-10 row-stage source path differs from its reviewed lock.")
  endif()
  set(QND_MU10_ROW_STAGE_INPUTS "${QND_MU10_ROW_STAGE_LOCK}")
  string(JSON _mu10_row_stage_artifact_count LENGTH
    "${QND_MU10_ROW_STAGE_LOCK_JSON}" artifacts)
  if(NOT _mu10_row_stage_artifact_count EQUAL 3)
    message(FATAL_ERROR "Expected three locked MU-10 row-stage build artifacts.")
  endif()
  foreach(_artifact_index RANGE 0 ${_mu10_row_stage_artifact_count})
    if(_artifact_index EQUAL _mu10_row_stage_artifact_count)
      break()
    endif()
    string(JSON _artifact_path GET "${QND_MU10_ROW_STAGE_LOCK_JSON}"
      artifacts ${_artifact_index} path)
    string(JSON _artifact_size GET "${QND_MU10_ROW_STAGE_LOCK_JSON}"
      artifacts ${_artifact_index} bytes)
    string(JSON _artifact_sha256 GET "${QND_MU10_ROW_STAGE_LOCK_JSON}"
      artifacts ${_artifact_index} sha256)
    set(_artifact_file "${QND_MU10_COMPONENT_ROOT}/selected_row_stage/${_artifact_path}")
    if(NOT EXISTS "${_artifact_file}")
      message(FATAL_ERROR "Missing locked MU-10 row-stage artifact: ${_artifact_path}")
    endif()
    file(SIZE "${_artifact_file}" _actual_artifact_size)
    file(SHA256 "${_artifact_file}" _actual_artifact_sha256)
    if(NOT _actual_artifact_size EQUAL _artifact_size OR
        NOT _actual_artifact_sha256 STREQUAL _artifact_sha256)
      message(FATAL_ERROR "MU-10 row-stage source differs from its reviewed lock: ${_artifact_path}")
    endif()
    list(APPEND QND_MU10_ROW_STAGE_INPUTS "${_artifact_file}")
  endforeach()
  foreach(_receipt_key IN ITEMS implementationReceipt naturalEventJoinReceipt)
    string(JSON _receipt_path GET "${QND_MU10_ROW_STAGE_LOCK_JSON}"
      evidence ${_receipt_key} path)
    string(JSON _receipt_sha256 GET "${QND_MU10_ROW_STAGE_LOCK_JSON}"
      evidence ${_receipt_key} sha256)
    set(_receipt_file "${QND_MU10_SOURCE_ROOT}/${_receipt_path}")
    if(NOT EXISTS "${_receipt_file}")
      message(FATAL_ERROR "Missing MU-10 row-stage evidence receipt: ${_receipt_path}")
    endif()
    file(SHA256 "${_receipt_file}" _actual_receipt_sha256)
    if(NOT _actual_receipt_sha256 STREQUAL _receipt_sha256)
      message(FATAL_ERROR "MU-10 row-stage evidence receipt changed: ${_receipt_path}")
    endif()
    list(APPEND QND_MU10_ROW_STAGE_INPUTS "${_receipt_file}")
  endforeach()
  set(QND_MU10_THRESHOLD_LOCK
    "${CMAKE_CURRENT_SOURCE_DIR}/config/mu10-selector-threshold-lock-v1.json")
  if(NOT EXISTS "${QND_MU10_THRESHOLD_LOCK}")
    message(FATAL_ERROR "Missing hash-bound MU-10 selector-threshold component lock.")
  endif()
  file(READ "${QND_MU10_THRESHOLD_LOCK}" QND_MU10_THRESHOLD_LOCK_JSON)
  string(JSON _mu10_threshold_schema GET "${QND_MU10_THRESHOLD_LOCK_JSON}"
    schemaVersion)
  string(JSON _mu10_threshold_commit GET "${QND_MU10_THRESHOLD_LOCK_JSON}"
    sourceCommit)
  string(JSON _mu10_threshold_root GET "${QND_MU10_THRESHOLD_LOCK_JSON}"
    rootRelativePath)
  if(NOT _mu10_threshold_schema EQUAL 1 OR
      NOT _mu10_threshold_commit STREQUAL _mu10_backend_lock_commit)
    message(FATAL_ERROR "MU-10 selector-threshold source identity does not match the approved experimental checkout.")
  endif()
  file(RELATIVE_PATH _mu10_threshold_actual_root "${QND_MU10_SOURCE_ROOT}"
    "${QND_MU10_COMPONENT_ROOT}/selector_threshold")
  if(NOT _mu10_threshold_actual_root STREQUAL _mu10_threshold_root)
    message(FATAL_ERROR "MU-10 selector-threshold source path differs from its reviewed lock.")
  endif()
  set(QND_MU10_THRESHOLD_INPUTS "${QND_MU10_THRESHOLD_LOCK}")
  string(JSON _mu10_threshold_artifact_count LENGTH
    "${QND_MU10_THRESHOLD_LOCK_JSON}" artifacts)
  if(NOT _mu10_threshold_artifact_count EQUAL 3)
    message(FATAL_ERROR "Expected three locked MU-10 selector-threshold build artifacts.")
  endif()
  foreach(_artifact_index RANGE 0 ${_mu10_threshold_artifact_count})
    if(_artifact_index EQUAL _mu10_threshold_artifact_count)
      break()
    endif()
    string(JSON _artifact_path GET "${QND_MU10_THRESHOLD_LOCK_JSON}"
      artifacts ${_artifact_index} path)
    string(JSON _artifact_size GET "${QND_MU10_THRESHOLD_LOCK_JSON}"
      artifacts ${_artifact_index} bytes)
    string(JSON _artifact_sha256 GET "${QND_MU10_THRESHOLD_LOCK_JSON}"
      artifacts ${_artifact_index} sha256)
    set(_artifact_file "${QND_MU10_COMPONENT_ROOT}/selector_threshold/${_artifact_path}")
    if(NOT EXISTS "${_artifact_file}")
      message(FATAL_ERROR "Missing locked MU-10 selector-threshold artifact: ${_artifact_path}")
    endif()
    file(SIZE "${_artifact_file}" _actual_artifact_size)
    file(SHA256 "${_artifact_file}" _actual_artifact_sha256)
    if(NOT _actual_artifact_size EQUAL _artifact_size OR
        NOT _actual_artifact_sha256 STREQUAL _artifact_sha256)
      message(FATAL_ERROR "MU-10 selector-threshold source differs from its reviewed lock: ${_artifact_path}")
    endif()
    list(APPEND QND_MU10_THRESHOLD_INPUTS "${_artifact_file}")
  endforeach()
  foreach(_receipt_key IN ITEMS
      implementationReceipt naturalKey64JoinReceipt naturalRowSelectionReceipt)
    string(JSON _receipt_path GET "${QND_MU10_THRESHOLD_LOCK_JSON}"
      evidence ${_receipt_key} path)
    string(JSON _receipt_sha256 GET "${QND_MU10_THRESHOLD_LOCK_JSON}"
      evidence ${_receipt_key} sha256)
    set(_receipt_file "${QND_MU10_SOURCE_ROOT}/${_receipt_path}")
    if(NOT EXISTS "${_receipt_file}")
      message(FATAL_ERROR "Missing MU-10 selector-threshold evidence receipt: ${_receipt_path}")
    endif()
    file(SHA256 "${_receipt_file}" _actual_receipt_sha256)
    if(NOT _actual_receipt_sha256 STREQUAL _receipt_sha256)
      message(FATAL_ERROR "MU-10 selector-threshold evidence receipt changed: ${_receipt_path}")
    endif()
    list(APPEND QND_MU10_THRESHOLD_INPUTS "${_receipt_file}")
  endforeach()
  set(QND_MU10_THRESHOLD_SOURCE_LOCK
    "${CMAKE_CURRENT_SOURCE_DIR}/config/mu10-threshold-source-lock-v2.json")
  if(NOT EXISTS "${QND_MU10_THRESHOLD_SOURCE_LOCK}")
    message(FATAL_ERROR "Missing hash-bound MU-10 R4 threshold-source evidence lock.")
  endif()
  file(READ "${QND_MU10_THRESHOLD_SOURCE_LOCK}" QND_MU10_THRESHOLD_SOURCE_LOCK_JSON)
  string(JSON _mu10_threshold_source_schema GET
    "${QND_MU10_THRESHOLD_SOURCE_LOCK_JSON}" schemaVersion)
  if(NOT _mu10_threshold_source_schema EQUAL 2)
    message(FATAL_ERROR "Unsupported MU-10 threshold-source evidence lock schema.")
  endif()
  set(QND_MU10_THRESHOLD_SOURCE_INPUTS "${QND_MU10_THRESHOLD_SOURCE_LOCK}")
  foreach(_group IN ITEMS sourceEvidence outputEvidence implementationArtifacts)
    string(JSON _artifact_count LENGTH "${QND_MU10_THRESHOLD_SOURCE_LOCK_JSON}"
      ${_group})
    if(_group STREQUAL "sourceEvidence")
      set(_expected_count 5)
      set(_evidence_root "${QND_MU10_SOURCE_ROOT}")
    elseif(_group STREQUAL "outputEvidence")
      set(_expected_count 6)
      set(_evidence_root "${QND_MU10_THRESHOLD_DELTA_OUTPUT_ROOT}")
    else()
      set(_expected_count 7)
      set(_evidence_root "${CMAKE_CURRENT_SOURCE_DIR}")
    endif()
    if(NOT _artifact_count EQUAL _expected_count)
      message(FATAL_ERROR "Unexpected artifact count in MU-10 threshold-source lock group ${_group}.")
    endif()
    foreach(_artifact_index RANGE 0 ${_artifact_count})
      if(_artifact_index EQUAL _artifact_count)
        break()
      endif()
      string(JSON _artifact_path GET "${QND_MU10_THRESHOLD_SOURCE_LOCK_JSON}"
        ${_group} ${_artifact_index} path)
      string(JSON _artifact_size GET "${QND_MU10_THRESHOLD_SOURCE_LOCK_JSON}"
        ${_group} ${_artifact_index} bytes)
      string(JSON _artifact_sha256 GET "${QND_MU10_THRESHOLD_SOURCE_LOCK_JSON}"
        ${_group} ${_artifact_index} sha256)
      set(_artifact_file "${_evidence_root}/${_artifact_path}")
      if(NOT EXISTS "${_artifact_file}")
        message(FATAL_ERROR "Missing locked MU-10 threshold-source artifact: ${_artifact_path}")
      endif()
      file(SIZE "${_artifact_file}" _actual_artifact_size)
      file(SHA256 "${_artifact_file}" _actual_artifact_sha256)
      if(NOT _actual_artifact_size EQUAL _artifact_size OR
          NOT _actual_artifact_sha256 STREQUAL _artifact_sha256)
        message(FATAL_ERROR "MU-10 threshold-source artifact differs from its lock: ${_artifact_path}")
      endif()
      list(APPEND QND_MU10_THRESHOLD_SOURCE_INPUTS "${_artifact_file}")
    endforeach()
  endforeach()
  set(QND_MU10_WAVE_CANDIDATE_LOCK
    "${CMAKE_CURRENT_SOURCE_DIR}/config/mu10-wave-address-candidate-lock-v2.json")
  if(NOT EXISTS "${QND_MU10_WAVE_CANDIDATE_LOCK}")
    message(FATAL_ERROR "Missing hash-bound MU-10 row-wave candidate evidence lock.")
  endif()
  file(READ "${QND_MU10_WAVE_CANDIDATE_LOCK}"
    QND_MU10_WAVE_CANDIDATE_LOCK_JSON)
  string(JSON _mu10_wave_candidate_schema GET
    "${QND_MU10_WAVE_CANDIDATE_LOCK_JSON}" schemaVersion)
  if(NOT _mu10_wave_candidate_schema EQUAL 2)
    message(FATAL_ERROR "Unsupported MU-10 row-wave candidate evidence lock schema.")
  endif()
  set(QND_MU10_WAVE_CANDIDATE_INPUTS "${QND_MU10_WAVE_CANDIDATE_LOCK}")
  foreach(_group IN ITEMS sourceEvidence outputEvidence implementationArtifacts)
    string(JSON _artifact_count LENGTH "${QND_MU10_WAVE_CANDIDATE_LOCK_JSON}"
      ${_group})
    if(_group STREQUAL "sourceEvidence")
      set(_expected_count 9)
      set(_evidence_root "${QND_MU10_SOURCE_ROOT}")
    elseif(_group STREQUAL "outputEvidence")
      set(_expected_count 3)
      set(_evidence_root "${QND_MU10_THRESHOLD_DELTA_OUTPUT_ROOT}")
    else()
      set(_expected_count 7)
      set(_evidence_root "${CMAKE_CURRENT_SOURCE_DIR}")
    endif()
    if(NOT _artifact_count EQUAL _expected_count)
      message(FATAL_ERROR "Unexpected artifact count in MU-10 row-wave lock group ${_group}.")
    endif()
    foreach(_artifact_index RANGE 0 ${_artifact_count})
      if(_artifact_index EQUAL _artifact_count)
        break()
      endif()
      string(JSON _artifact_path GET "${QND_MU10_WAVE_CANDIDATE_LOCK_JSON}"
        ${_group} ${_artifact_index} path)
      string(JSON _artifact_size GET "${QND_MU10_WAVE_CANDIDATE_LOCK_JSON}"
        ${_group} ${_artifact_index} bytes)
      string(JSON _artifact_sha256 GET "${QND_MU10_WAVE_CANDIDATE_LOCK_JSON}"
        ${_group} ${_artifact_index} sha256)
      set(_artifact_file "${_evidence_root}/${_artifact_path}")
      if(NOT EXISTS "${_artifact_file}")
        message(FATAL_ERROR "Missing locked MU-10 row-wave artifact: ${_artifact_path}")
      endif()
      file(SIZE "${_artifact_file}" _actual_artifact_size)
      file(SHA256 "${_artifact_file}" _actual_artifact_sha256)
      if(NOT _actual_artifact_size EQUAL _artifact_size OR
          NOT _actual_artifact_sha256 STREQUAL _artifact_sha256)
        message(FATAL_ERROR "MU-10 row-wave artifact differs from its lock: ${_artifact_path}")
      endif()
      list(APPEND QND_MU10_WAVE_CANDIDATE_INPUTS "${_artifact_file}")
    endforeach()
  endforeach()
  # Verify the complete transitive build input set before executing its CMake.
  # The historical candidate receipt omitted three dependency build files.
  set(_mu10_build_lock "${CMAKE_CURRENT_SOURCE_DIR}/config/mu10-component-build-lock-v1.json")
  file(READ "${_mu10_build_lock}" _mu10_build_lock_json)
  string(JSON _mu10_build_lock_schema GET "${_mu10_build_lock_json}" schemaVersion)
  string(JSON _mu10_build_lock_count LENGTH "${_mu10_build_lock_json}" artifacts)
  if(NOT _mu10_build_lock_schema EQUAL 1 OR NOT _mu10_build_lock_count EQUAL 3)
    message(FATAL_ERROR "Unsupported MU-10 transitive component build lock.")
  endif()
  set(_mu10_component_locked_inputs ${_mu10_candidate_locked_inputs}
    ${QND_MU10_ROW_STAGE_INPUTS} ${QND_MU10_THRESHOLD_INPUTS})
  foreach(_artifact_index RANGE 0 2)
    string(JSON _artifact_path GET "${_mu10_build_lock_json}" artifacts ${_artifact_index} path)
    string(JSON _artifact_size GET "${_mu10_build_lock_json}" artifacts ${_artifact_index} bytes)
    string(JSON _artifact_sha256 GET "${_mu10_build_lock_json}" artifacts ${_artifact_index} sha256)
    set(_artifact_file "${QND_MU10_COMPONENT_ROOT}/${_artifact_path}")
    file(SIZE "${_artifact_file}" _actual_artifact_size)
    file(SHA256 "${_artifact_file}" _actual_artifact_sha256)
    if(NOT _actual_artifact_size EQUAL _artifact_size OR
        NOT _actual_artifact_sha256 STREQUAL _artifact_sha256)
      message(FATAL_ERROR "MU-10 transitive component build input changed: ${_artifact_path}")
    endif()
    list(APPEND _mu10_component_locked_inputs "${_artifact_file}")
  endforeach()
  set(QND_MU10_COMPONENT_INPUTS ${_mu10_candidate_locked_inputs} "${_mu10_build_lock}")
  foreach(_mu10_component IN ITEMS
      note_path_c582_candidate c582_table note_path_candidate
      note_config_lookup note_config_candidate_gate
      selector_threshold selector_row_candidates selected_row_stage)
    file(GLOB_RECURSE _mu10_component_files CONFIGURE_DEPENDS
      "${QND_MU10_COMPONENT_ROOT}/${_mu10_component}/CMakeLists.txt"
      "${QND_MU10_COMPONENT_ROOT}/${_mu10_component}/include/*"
      "${QND_MU10_COMPONENT_ROOT}/${_mu10_component}/src/*")
    foreach(_component_input IN LISTS _mu10_component_files)
      list(FIND _mu10_component_locked_inputs "${_component_input}" _component_lock_index)
      if(_component_lock_index EQUAL -1)
        message(FATAL_ERROR "Unreviewed MU-10 transitive build input: ${_component_input}")
      endif()
    endforeach()
    list(APPEND QND_MU10_COMPONENT_INPUTS ${_mu10_component_files})
  endforeach()
  add_subdirectory(
    "${QND_MU10_COMPONENT_ROOT}/note_path_c582_candidate"
    dependencies/mu10-note-path-c582-candidate EXCLUDE_FROM_ALL)
  add_subdirectory(
    "${QND_MU10_COMPONENT_ROOT}/selected_row_stage"
    dependencies/mu10-selected-row-stage EXCLUDE_FROM_ALL)
  target_link_libraries(qnd_mu10_rom_voice_data_candidate PRIVATE
    romnezia_mu10_selected_row_stage_c
    romnezia_mu10_selector_row_candidates_c
    romnezia_mu10_selector_threshold_c
    qnd_mu10_threshold_source qnd_mu10_wave_candidate)
endif()
if(QND_ENABLE_MU10_OBOE_BACKEND)
  if(QND_MU10_EXPERIMENTAL_ROOT)
    set(_qnd_mu10_experimental_root "${QND_MU10_EXPERIMENTAL_ROOT}")
  else()
    set(_qnd_mu10_experimental_root "${QND_MU10_BACKEND_ROOT}/experimental")
  endif()
  if(NOT EXISTS "${_qnd_mu10_experimental_root}/CMakeLists.txt")
    message(FATAL_ERROR
      "QND_ENABLE_MU10_OBOE_BACKEND requires QND_MU10_EXPERIMENTAL_ROOT to identify the read-only experimental renderer source.")
  endif()
  set(_qnd_mu10_oboe_lock
    "${CMAKE_CURRENT_SOURCE_DIR}/config/mu10-oboe-backend-lock-v6.json")
  if(NOT EXISTS "${_qnd_mu10_oboe_lock}")
    message(FATAL_ERROR "Missing hash-bound QnD MU-10 Oboe source lock.")
  endif()
  file(READ "${_qnd_mu10_oboe_lock}" _qnd_mu10_oboe_lock_json)
  string(JSON _qnd_mu10_oboe_lock_schema GET "${_qnd_mu10_oboe_lock_json}" schemaVersion)
  string(JSON _qnd_mu10_oboe_lock_disposition GET "${_qnd_mu10_oboe_lock_json}" sourceDisposition)
  string(JSON _qnd_mu10_oboe_lock_relative_root GET "${_qnd_mu10_oboe_lock_json}" rootRelativePath)
  if(NOT _qnd_mu10_oboe_lock_schema EQUAL 1 OR
     NOT _qnd_mu10_oboe_lock_disposition STREQUAL "read-only-software-reference-experiment")
    message(FATAL_ERROR "Unsupported QnD MU-10 Oboe source lock disposition.")
  endif()
  get_filename_component(_qnd_mu10_source_root
    "${_qnd_mu10_experimental_root}/../../../.." ABSOLUTE)
  file(RELATIVE_PATH _qnd_mu10_oboe_actual_root
    "${_qnd_mu10_source_root}" "${_qnd_mu10_experimental_root}")
  if(NOT _qnd_mu10_oboe_actual_root STREQUAL _qnd_mu10_oboe_lock_relative_root)
    message(FATAL_ERROR "QnD MU-10 Oboe renderer root differs from its reviewed source lock.")
  endif()
  string(JSON _qnd_mu10_oboe_artifact_count LENGTH "${_qnd_mu10_oboe_lock_json}" artifacts)
  set(_qnd_mu10_oboe_locked_paths)
  foreach(_artifact_index RANGE 0 ${_qnd_mu10_oboe_artifact_count})
    if(_artifact_index EQUAL _qnd_mu10_oboe_artifact_count)
      break()
    endif()
    string(JSON _artifact_path GET "${_qnd_mu10_oboe_lock_json}" artifacts ${_artifact_index} path)
    string(JSON _artifact_size GET "${_qnd_mu10_oboe_lock_json}" artifacts ${_artifact_index} bytes)
    string(JSON _artifact_sha GET "${_qnd_mu10_oboe_lock_json}" artifacts ${_artifact_index} sha256)
    set(_artifact_file "${_qnd_mu10_experimental_root}/${_artifact_path}")
    if(NOT EXISTS "${_artifact_file}")
      message(FATAL_ERROR "Missing locked MU-10 Oboe source artifact: ${_artifact_path}")
    endif()
    file(SIZE "${_artifact_file}" _actual_artifact_size)
    file(SHA256 "${_artifact_file}" _actual_artifact_sha)
    if(NOT _actual_artifact_size EQUAL _artifact_size OR
       NOT _actual_artifact_sha STREQUAL _artifact_sha)
      message(FATAL_ERROR "MU-10 Oboe source differs from its QnD lock: ${_artifact_path}")
    endif()
    list(APPEND _qnd_mu10_oboe_locked_paths "${_artifact_path}")
    list(APPEND _qnd_mu10_oboe_inputs "${_artifact_file}")
  endforeach()
  file(GLOB_RECURSE _qnd_mu10_oboe_compile_inputs CONFIGURE_DEPENDS
    "${_qnd_mu10_experimental_root}/CMakeLists.txt"
    "${_qnd_mu10_experimental_root}/include/*"
    "${_qnd_mu10_experimental_root}/src/*")
  list(APPEND _qnd_mu10_oboe_compile_inputs
    "${_qnd_mu10_experimental_root}/../include/mu10_word_conversion.h"
    "${_qnd_mu10_experimental_root}/../src/word_conversion.c")
  foreach(_compile_input IN LISTS _qnd_mu10_oboe_compile_inputs)
    file(RELATIVE_PATH _compile_relative
      "${_qnd_mu10_experimental_root}" "${_compile_input}")
    list(FIND _qnd_mu10_oboe_locked_paths "${_compile_relative}" _compile_lock_index)
    if(_compile_lock_index EQUAL -1)
      message(FATAL_ERROR "Unreviewed MU-10 Oboe compile input is outside the QnD source lock: ${_compile_relative}")
    endif()
  endforeach()
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${_qnd_mu10_oboe_lock}" ${_qnd_mu10_oboe_inputs})
  set(MU10_EXPERIMENTAL_BUILD_TESTING OFF)
  add_subdirectory("${_qnd_mu10_experimental_root}"
    dependencies/mu10-experimental EXCLUDE_FROM_ALL)
  # The original v6 inputs were verified above. Compile the QnD PCM reader
  # adaptation from the build tree and keep the pinned inputs read-only.
  set(_qnd_mu10_generated "${CMAKE_CURRENT_BINARY_DIR}/dependencies/qnd-mu10-generated")
  set(_qnd_mu10_adapter "${CMAKE_CURRENT_SOURCE_DIR}/scripts/Prepare-Mu10GeneratedPlayback.py")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_qnd_mu10_adapter}")
  execute_process(COMMAND "${Python3_EXECUTABLE}" "${_qnd_mu10_adapter}"
    --source "${_qnd_mu10_experimental_root}" --output "${_qnd_mu10_generated}"
    COMMAND_ERROR_IS_FATAL ANY)
  set_source_files_properties("${_qnd_mu10_experimental_root}/src/mu10_experimental_backend.cpp"
    TARGET_DIRECTORY romnezia_mu10_experimental PROPERTIES HEADER_FILE_ONLY TRUE)
  target_sources(romnezia_mu10_experimental PRIVATE
    "${_qnd_mu10_generated}/src/mu10_experimental_backend.cpp")
  target_include_directories(romnezia_mu10_experimental
    PUBLIC "${_qnd_mu10_generated}/include"
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
  # Compile the additive ROM preparation helpers against QnD's accepted ADEL
  # headers. Never put the newer owner's render.h/vtable on the include path.
  set(_qnd_mu10_compat "${CMAKE_CURRENT_BINARY_DIR}/dependencies/mu10-rom-compat")
  file(MAKE_DIRECTORY "${_qnd_mu10_compat}/include/gehenna/adel")
  foreach(_header IN ITEMS native_rom.h yamaha_mu10_transform.h)
    configure_file("${_qnd_mu10_source_root}/engine/adel/include/gehenna/adel/${_header}"
      "${_qnd_mu10_compat}/include/gehenna/adel/${_header}" COPYONLY)
  endforeach()
  target_sources(romnezia_mu10_experimental PRIVATE
    "${_qnd_mu10_source_root}/engine/adel/src/rom/native_rom.cpp"
    "${_qnd_mu10_source_root}/engine/adel/src/rom/yamaha_mu10_transform.c")
  target_include_directories(romnezia_mu10_experimental PRIVATE "${_qnd_mu10_compat}/include")
endif()

set(QND_MUNT_DIR "${CMAKE_CURRENT_BINARY_DIR}/dependencies/qnd-munt")
execute_process(COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/Prepare-Munt.py"
  "${QND_RESEARCH_ROOT}/third_party/munt/mt32emu" "${QND_MUNT_DIR}" COMMAND_ERROR_IS_FATAL ANY)
add_subdirectory("${QND_MUNT_DIR}" dependencies/munt EXCLUDE_FROM_ALL)
set(QND_VSC_DIR "${CMAKE_CURRENT_BINARY_DIR}/dependencies/qnd-vsc")
# Parked candidates do not adapt the delivered runtime at all. Their standalone
# source/mapping tests remain available without becoming product dependencies.
set(QND_PREPARE_SCVA_TVA OFF)
foreach(_candidate QND_ENABLE_SCVA_MEL_TVA_CANDIDATE QND_ENABLE_SCVA_MEL_TVA_TIMING_ONLY
  QND_ENABLE_SCVA_MEL_TVA_ENVELOPE_PATH_ONLY QND_ENABLE_SCVA_MEL_TVA_LEVELS_ONLY QND_ENABLE_SCVA_MEL_TVA_RELEASE_SCALE_ONLY)
  if(${_candidate})
    set(QND_PREPARE_SCVA_TVA ON)
  endif()
endforeach()
execute_process(COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/Prepare-Vsc.py"
  "${QND_RESEARCH_ROOT}/engine/backends/sc88" "${QND_VSC_DIR}"
  "--candidate-tva=${QND_PREPARE_SCVA_TVA}" "--candidate-lfo=${QND_ENABLE_SCVA_PITCH_LFO_CANDIDATE}"
  COMMAND_ERROR_IS_FATAL ANY)
set(QND_CANVAS_MAP "${CMAKE_CURRENT_SOURCE_DIR}/config/canvas-factory-v1.json")
set(QND_CANVAS_PREPARE "${CMAKE_CURRENT_SOURCE_DIR}/scripts/Prepare-CanvasRuntime.py")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${QND_CANVAS_MAP}" "${QND_CANVAS_PREPARE}")
execute_process(COMMAND "${Python3_EXECUTABLE}" "${QND_CANVAS_PREPARE}" "${QND_VSC_DIR}" "${QND_CANVAS_MAP}"
  COMMAND_ERROR_IS_FATAL ANY)
# Keep the pinned research checkout read-only. The QnD SCVA CC1 lane supplies
# an isolated ADEL reducer copy with the GS receive-modulation gate semantics.
get_target_property(QND_ADEL_SOURCES romnezia_adel SOURCES)
list(FILTER QND_ADEL_SOURCES EXCLUDE REGEX "(^|/)src/midi_state\\.cpp$")
set_property(TARGET romnezia_adel PROPERTY SOURCES ${QND_ADEL_SOURCES}
  "${QND_VSC_DIR}/adel/src/midi_state.cpp")
get_target_property(QND_SC88_SOURCES romnezia_adel_sc88 SOURCES)
list(REMOVE_ITEM QND_SC88_SOURCES src/sc88_backend.cpp src/sc88_realtime.cpp src/sc88_dry_voice.cpp src/sccore_reference.cpp src/sc88_dry_articulation.cpp)
set_property(TARGET romnezia_adel_sc88 PROPERTY SOURCES ${QND_SC88_SOURCES}
  "${QND_VSC_DIR}/sc88_backend_canvas.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/src/CanvasControlCodec.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/CanvasFullControlCodec.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/CanvasFullProjection.cpp"
  "${QND_VSC_DIR}/sc88_realtime.cpp" "${QND_VSC_DIR}/sc88_dry_voice.cpp" "${QND_VSC_DIR}/sccore_reference.cpp" "${QND_VSC_DIR}/sc88_dry_articulation.cpp")
target_include_directories(romnezia_adel_sc88 BEFORE PUBLIC "${QND_VSC_DIR}/include" "${CMAKE_CURRENT_SOURCE_DIR}/src")
option(QND_ENABLE_SCVA_MEL_TVA_CANDIDATE
  "Enable the experimental combined SCCore melodic SCVA TVA candidate" OFF)
option(QND_ENABLE_SCVA_MEL_TVA_TIMING_ONLY
  "Qualification ablation: candidate TVA timing with the legacy envelope runtime" OFF)
option(QND_ENABLE_SCVA_MEL_TVA_ENVELOPE_PATH_ONLY
  "Qualification ablation: native SCVA envelope path with existing TVA timing" OFF)
option(QND_ENABLE_SCVA_MEL_TVA_LEVELS_ONLY
  "Qualification ablation: native SCCore melodic TVA stage targets with the existing runtime" OFF)
option(QND_ENABLE_SCVA_MEL_TVA_RELEASE_SCALE_ONLY
  "Qualification ablation: remove the legacy 4x release stretch while keeping current timing" OFF)
option(QND_ENABLE_SCVA_PITCH_LFO_CANDIDATE
  "Qualification candidate: deterministic SCCore melodic pitch LFOs" OFF)
option(QND_ENABLE_SCVA_TVF_ATTRIBUTION_BYPASS
  "Qualification ablation: bypass QnD's approximate TVF for SCCore-backed SCVA voices" OFF)
if(QND_ENABLE_SCVA_MEL_TVA_CANDIDATE AND
   (QND_ENABLE_SCVA_MEL_TVA_TIMING_ONLY OR
    QND_ENABLE_SCVA_MEL_TVA_ENVELOPE_PATH_ONLY OR
    QND_ENABLE_SCVA_MEL_TVA_LEVELS_ONLY OR
    QND_ENABLE_SCVA_MEL_TVA_RELEASE_SCALE_ONLY))
  message(FATAL_ERROR "Select only one SCVA melodic TVA qualification mode")
endif()
if(QND_ENABLE_SCVA_MEL_TVA_TIMING_ONLY AND
   (QND_ENABLE_SCVA_MEL_TVA_ENVELOPE_PATH_ONLY OR
    QND_ENABLE_SCVA_MEL_TVA_LEVELS_ONLY OR
    QND_ENABLE_SCVA_MEL_TVA_RELEASE_SCALE_ONLY))
  message(FATAL_ERROR "Select only one SCVA melodic TVA qualification mode")
endif()
if(QND_ENABLE_SCVA_MEL_TVA_ENVELOPE_PATH_ONLY AND
   (QND_ENABLE_SCVA_MEL_TVA_LEVELS_ONLY OR
    QND_ENABLE_SCVA_MEL_TVA_RELEASE_SCALE_ONLY))
  message(FATAL_ERROR "Select only one SCVA melodic TVA qualification mode")
endif()
if(QND_ENABLE_SCVA_MEL_TVA_LEVELS_ONLY AND
   QND_ENABLE_SCVA_MEL_TVA_RELEASE_SCALE_ONLY)
  message(FATAL_ERROR "Select only one SCVA melodic TVA qualification mode")
endif()
if(QND_ENABLE_SCVA_MEL_TVA_CANDIDATE)
  target_compile_definitions(romnezia_adel_sc88 PRIVATE
    QND_ENABLE_SCVA_MEL_TVA_CANDIDATE=1)
elseif(QND_ENABLE_SCVA_MEL_TVA_TIMING_ONLY)
  target_compile_definitions(romnezia_adel_sc88 PRIVATE
    QND_ENABLE_SCVA_MEL_TVA_TIMING_ONLY=1)
elseif(QND_ENABLE_SCVA_MEL_TVA_ENVELOPE_PATH_ONLY)
  target_compile_definitions(romnezia_adel_sc88 PRIVATE
    QND_ENABLE_SCVA_MEL_TVA_ENVELOPE_PATH_ONLY=1)
elseif(QND_ENABLE_SCVA_MEL_TVA_LEVELS_ONLY)
  target_compile_definitions(romnezia_adel_sc88 PRIVATE
    QND_ENABLE_SCVA_MEL_TVA_LEVELS_ONLY=1)
elseif(QND_ENABLE_SCVA_MEL_TVA_RELEASE_SCALE_ONLY)
  target_compile_definitions(romnezia_adel_sc88 PRIVATE
    QND_ENABLE_SCVA_MEL_TVA_RELEASE_SCALE_ONLY=1)
endif()
if(QND_ENABLE_SCVA_PITCH_LFO_CANDIDATE)
  # The candidate conditionally changes Sc88DryAlphaEngine's private Voice
  # layout in its generated header. Propagate the layout selector to every
  # target that includes that header to keep the class definition ODR-safe.
  target_compile_definitions(romnezia_adel_sc88 PUBLIC
    QND_ENABLE_SCVA_PITCH_LFO_CANDIDATE=1)
endif()
if(QND_ENABLE_SCVA_TVF_ATTRIBUTION_BYPASS)
  target_compile_definitions(romnezia_adel_sc88 PRIVATE
    QND_ENABLE_SCVA_TVF_ATTRIBUTION_BYPASS=1)
endif()
set(QND_GM98_SOURCE "${CMAKE_CURRENT_BINARY_DIR}/dependencies/qnd-gm98/gm98_backend.cpp")
execute_process(COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/Prepare-Gm98.py"
  "${QND_RESEARCH_ROOT}/engine/backends/gm98/src/gm98_backend.cpp" "${QND_GM98_SOURCE}"
  COMMAND_ERROR_IS_FATAL ANY)
set_property(TARGET romnezia_adel_gm98 PROPERTY SOURCES "${QND_GM98_SOURCE}")
target_include_directories(romnezia_adel_gm98 PRIVATE src)
set(QND_EMUSC_DIR "${CMAKE_CURRENT_BINARY_DIR}/dependencies/qnd-emusc")
execute_process(COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/Prepare-Emusc.py"
  "${QND_RESEARCH_ROOT}/third_party/emusc/libemusc/src" "${QND_EMUSC_DIR}"
  COMMAND_ERROR_IS_FATAL ANY)
file(GLOB QND_EMUSC_SOURCES "${QND_EMUSC_DIR}/*.cc")
add_library(qnd_emusc STATIC ${QND_EMUSC_SOURCES})
target_include_directories(qnd_emusc PUBLIC "${QND_EMUSC_DIR}" PRIVATE src)
target_link_libraries(qnd_emusc PRIVATE romnezia::project_options)
set(JUCE_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(JUCE_BUILD_EXTRAS OFF CACHE BOOL "" FORCE)
set(JUCE_COPY_PLUGIN_AFTER_BUILD OFF CACHE BOOL "" FORCE)
add_subdirectory("${QND_JUCE_ROOT}" dependencies/juce EXCLUDE_FROM_ALL)

function(qnd_add_art_resources target data_name)
  set(output_dir "${CMAKE_CURRENT_BINARY_DIR}/embedded-art/${target}")
  set(producer "${CMAKE_CURRENT_SOURCE_DIR}/scripts/Stage-EmbeddedPng.py")
  set(images)
  set(resources)
  foreach(input IN LISTS ARGN)
    if(input MATCHES "\\.png$")
      get_filename_component(image "${input}" ABSOLUTE)
      get_filename_component(name "${image}" NAME)
      list(APPEND images "${image}")
      list(APPEND resources "${output_dir}/${name}")
    else()
      list(APPEND resources "${input}")
    endif()
  endforeach()
  if(images)
    execute_process(COMMAND "${Python3_EXECUTABLE}" "${producer}" --output-dir "${output_dir}" ${images}
      COMMAND_ERROR_IS_FATAL ANY)
  endif()
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${producer}" ${images})
  juce_add_binary_data(${target} HEADER_NAME ${data_name}.h NAMESPACE ${data_name} SOURCES ${resources})
endfunction()

set(QND_VST3_NOTICE "${CMAKE_CURRENT_BINARY_DIR}/notices/Steinberg-VST3-SDK-MIT.txt")
configure_file(
  "${QND_JUCE_ROOT}/modules/juce_audio_processors_headless/format_types/VST3_SDK/LICENSE.txt"
  "${QND_VST3_NOTICE}" COPYONLY)
set(_qnd_psx_notice "")
if(QND_ENABLE_MOODX_PSX)
  set(_qnd_psx_notice docs/licenses/MooD-X-PSX.txt)
endif()
qnd_add_art_resources(QndBrandResources QndBrandData
  ${_qnd_coin_resources}
  ${_qnd_seal_resources}
  LICENSE docs/JUCE-LICENSE.md "${QND_VST3_NOTICE}" docs/EMUSC-COPYING docs/EMUSC-COPYING.LESSER
  docs/MUNT-COPYING.txt docs/MUNT-COPYING.LESSER.txt docs/licenses/Munt-SHA1-Notice.txt
  docs/licenses/TabulaSonora-spec-BSD-3-Clause.txt ${_qnd_psx_notice}
  docs/licenses/QnD-Authored-Effects-MIT.txt docs/licenses/Third-Party-Library-Notices.txt)
# juceaide receives ASCII build paths; the canonical source folder is accented.
juce_add_binary_data(QndFontResources HEADER_NAME QndFontData.h NAMESPACE QndFontData
  SOURCES assets/fonts/SourceSans3-Regular.otf assets/fonts/SourceSans3-Semibold.otf
  assets/fonts/Cinzel.ttf assets/fonts/Fraunces.ttf
  assets/fonts/Silkscreen-Regular.ttf assets/fonts/Silkscreen-Bold.ttf
  assets/fonts/source-sans-OFL.txt assets/fonts/cinzel-OFL.txt
  assets/fonts/fraunces-OFL.txt assets/fonts/silkscreen-OFL.txt)
qnd_add_art_resources(QndFaderResources QndFaderData
  assets/controls/archive-grip/saddle-cap.png
  assets/controls/archive-grip/console-cap.png
  assets/controls/NOTICE.txt
  assets/controls/soundcraft-saddle/soundcraft_saddle.png
  assets/controls/eq-saddle/eq_saddle_black.png
  assets/controls/eq-saddle/eq_saddle_red.png
  assets/controls/layer_fader_caps.png)
qnd_add_art_resources(QndStudy76Resources QndStudy76Data
  assets/controls/study76-master/study76_amp.png
  assets/controls/study76-master/study76_enclosure.png
  assets/controls/study76-master/study76_amp_volume_drag.png
  assets/controls/study76-master/study76_rms_left_negative.png
  assets/controls/study76-master/study76_rms_right_negative.png
  assets/controls/study76-master/study76_saddle_rest.png
  assets/controls/study76-master/study76_saddle_drag.png)
qnd_add_art_resources(QndConsoleResources QndConsoleData
  assets/controls/console-finish/console_chassis.png
  assets/controls/console-finish/console_panels.png
  assets/controls/console-finish/console_layer_panels.png
  assets/controls/console-finish/console_hot_elbows.png
  assets/controls/console-finish/console_version_plaque.png
  assets/controls/performance-wheels/performance_wheel_pitch.png
  assets/controls/performance-wheels/performance_wheel_mod.png)
set(_qnd_designer_program_sources
  programs/quiet-choir.qndprogram
  programs/factory/designer-96-raider.qndprogram
  programs/factory/designer-frog-jutsu.qndprogram
  programs/factory/designer-gorky-oboe.qndprogram
  programs/factory/designer-harp2fanfare.qndprogram
  programs/factory/designer-in-the-beginning.qndprogram
  programs/factory/designer-jericho-leadpad.qndprogram
  programs/factory/designer-lagging-gtr.qndprogram
  programs/factory/designer-lo-fi-strings.qndprogram
  programs/factory/designer-passport-please.qndprogram
  programs/factory/designer-standard-drumkit.qndprogram
  programs/factory/designer-standard-piano.qndprogram
  programs/factory/legacy-android-farm.qndprogram
  programs/factory/legacy-digital-muezzin.qndprogram
  programs/factory/legacy-distressed-kittens.qndprogram
  programs/factory/legacy-save-the-pianino.qndprogram
  programs/factory/legacy-space-voices-and-bass.qndprogram
  programs/factory/legacy-space-voices.qndprogram
  programs/factory/legacy-sweep-ensemble.qndprogram
  programs/factory/legacy-synth-bass-click.qndprogram
  programs/factory/legacy-the-mohawk.qndprogram)
set(QND_DESIGNER_PRESET_EXCLUSIONS "" CACHE FILEPATH "Designer preset exclusion list from QnD Preset Authoring")
if(QND_DESIGNER_PRESET_EXCLUSIONS)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${QND_DESIGNER_PRESET_EXCLUSIONS}")
  file(STRINGS "${QND_DESIGNER_PRESET_EXCLUSIONS}" _qnd_designer_removed ENCODING UTF-8)
  foreach(_qnd_source IN LISTS _qnd_designer_program_sources)
    get_filename_component(_qnd_preset_id "${_qnd_source}" NAME)
    if(_qnd_preset_id IN_LIST _qnd_designer_removed)
      list(REMOVE_ITEM _qnd_designer_program_sources "${_qnd_source}")
      list(REMOVE_ITEM _qnd_designer_removed "${_qnd_preset_id}")
    endif()
  endforeach()
  # Authoring exclusion lists may still name presets retired from the bank.
  list(REMOVE_ITEM _qnd_designer_removed
    amber-keys.qndprogram
    blue-observatory.qndprogram
    brickwork-bass.qndprogram
    glass-and-paper.qndprogram
    nightline-bass.qndprogram
    pocket-nylon.qndprogram
    rain-assembly.qndprogram
    ribbon-piano.qndprogram
    signal-toms.qndprogram
    silk-pizzicato.qndprogram
    slate-grand.qndprogram
    steam-reed.qndprogram
    studio-floor.qndprogram
    tin-roof-break.qndprogram
    twill-strings.qndprogram)
  if(_qnd_designer_removed)
    message(FATAL_ERROR "Unknown Designer preset IDs in the exclusion list: ${_qnd_designer_removed}")
  endif()
endif()
juce_add_binary_data(QndProgramBankResources HEADER_NAME QndProgramBankData.h NAMESPACE QndProgramBankData
  SOURCES ${_qnd_designer_program_sources}
  programs/roadside/roadside-bureau-01.qndprogram
  programs/roadside/roadside-bureau-02.qndprogram
  programs/roadside/roadside-bureau-03.qndprogram
  programs/roadside/roadside-bureau-04.qndprogram
  programs/roadside/roadside-bureau-05.qndprogram
  programs/roadside/roadside-bureau-06.qndprogram
  programs/roadside/roadside-bureau-07.qndprogram
  programs/roadside/roadside-bureau-08.qndprogram
  programs/roadside/roadside-bureau-09.qndprogram
  programs/roadside/roadside-bureau-10.qndprogram)
if(QND_ENABLE_HISTORICAL_GLYPH_ARTWORK)
  configure_file("${QND_BRAND_ROOT}/archive-seal-512.png" "${CMAKE_CURRENT_BINARY_DIR}/brand/archive-seal-512.png" COPYONLY)
  configure_file("${QND_BRAND_ROOT}/archive-seal-32.png" "${CMAKE_CURRENT_BINARY_DIR}/brand/archive-seal-32.png" COPYONLY)
endif()
set(_qnd_plugin_formats VST3)
if(QND_BUILD_STANDALONE)
  list(APPEND _qnd_plugin_formats Standalone)
endif()
juce_add_plugin(ROMneziaDesignerQnD
  ${_qnd_icon_args}
  VERSION ${PROJECT_VERSION}
  COMPANY_NAME "Gehenna Audio"
  BUNDLE_ID "audio.gehenna.romnezia.designer.qnd"
  PLUGIN_MANUFACTURER_CODE Ghen
  PLUGIN_CODE Rnqd
  PRODUCT_NAME "ROMneziaDesignerQnD"
  PLUGIN_NAME "${QND_HOST_PLUGIN_NAME}"
  FORMATS ${_qnd_plugin_formats}
  IS_SYNTH TRUE NEEDS_MIDI_INPUT TRUE NEEDS_MIDI_OUTPUT FALSE
  IS_MIDI_EFFECT FALSE EDITOR_WANTS_KEYBOARD_FOCUS TRUE
  COPY_PLUGIN_AFTER_BUILD FALSE NEEDS_WEB_BROWSER FALSE NEEDS_CURL FALSE)
if(MSVC AND TARGET ROMneziaDesignerQnD_VST3)
  # JUCE compiles its bundled static libpng in the DLL wrapper. Keep
  # libpng's _WINDLL detection from exporting its private entry points.
  target_compile_definitions(ROMneziaDesignerQnD_VST3 PRIVATE PNG_IMPEXP=)
endif()
if(WIN32 AND QND_ENABLE_HISTORICAL_GLYPH_ARTWORK AND NOT QND_ENABLE_MASTER_SEAL_ARTWORK)
  # Keep the individually gridded small frames instead of juceaide resampling.
  get_target_property(QND_ICON_FILE ROMneziaDesignerQnD JUCE_ICON_FILE)
  configure_file("${QND_BRAND_ROOT}/archive-seal.ico" "${QND_ICON_FILE}" COPYONLY)
endif()
if(QND_BUILD_STANDALONE)
  # Build beside the currently open local standalone; never replace a running
  # user's session or install globally.
  set_target_properties(ROMneziaDesignerQnD_Standalone PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_CURRENT_BINARY_DIR}/ROMneziaDesignerQnD_artefacts/Release/Standalone")

  # Keep JUCE's standalone lifecycle and versioned title. Adapt only where its
  # storage options are handed to ApplicationProperties, in the standalone TU.
  set(_qnd_juce_standalone "${QND_JUCE_ROOT}/modules/juce_audio_plugin_client/juce_audio_plugin_client_Standalone.cpp")
  file(SHA256 "${_qnd_juce_standalone}" _qnd_juce_standalone_sha)
  if(NOT _qnd_juce_standalone_sha STREQUAL "b101b63cebc9aebd7ed0a556addbd5543ee35e9645b655c13ceae902dc398c9a")
    message(FATAL_ERROR "The pinned JUCE standalone settings hook needs review.")
  endif()
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_qnd_juce_standalone}")
  file(READ "${_qnd_juce_standalone}" _qnd_standalone_source)
  string(REPLACE "#include <juce_audio_plugin_client/Standalone/juce_StandaloneFilterWindow.h>"
    "#include <juce_audio_plugin_client/Standalone/juce_StandaloneFilterWindow.h>\n#include \"StandaloneSettings.h\""
    _qnd_standalone_source "${_qnd_standalone_source}")
  string(REPLACE "        appProperties.setStorageParameters (options);"
    "        qnd::configureStandaloneSettings (options, JucePlugin_VersionString);\n        appProperties.setStorageParameters (options);"
    _qnd_standalone_source "${_qnd_standalone_source}")
  set(_qnd_standalone_wrapper "${CMAKE_CURRENT_BINARY_DIR}/generated/QndJuceStandalone.cpp")
  file(CONFIGURE OUTPUT "${_qnd_standalone_wrapper}" CONTENT "${_qnd_standalone_source}" @ONLY)
  get_target_property(_qnd_standalone_sources juce_audio_plugin_client_Standalone INTERFACE_SOURCES)
  if(NOT _qnd_juce_standalone IN_LIST _qnd_standalone_sources)
    message(FATAL_ERROR "Expected the pinned wrapper on the JUCE standalone target.")
  endif()
  list(REMOVE_ITEM _qnd_standalone_sources "${_qnd_juce_standalone}")
  list(APPEND _qnd_standalone_sources "${_qnd_standalone_wrapper}")
  set_property(TARGET juce_audio_plugin_client_Standalone PROPERTY INTERFACE_SOURCES "${_qnd_standalone_sources}")
  target_sources(ROMneziaDesignerQnD_Standalone PRIVATE src/StandaloneSettings.cpp)
endif()

# Keep JUCE's block-rate input and wrapper-owned bypass. Add QnD's live
# controller readback and parameter-only flush to a build-local wrapper copy.
set(_qnd_juce_vst3 "${QND_JUCE_ROOT}/modules/juce_audio_plugin_client/juce_audio_plugin_client_VST3.cpp")
file(SHA256 "${_qnd_juce_vst3}" _qnd_juce_vst3_sha)
if(NOT _qnd_juce_vst3_sha STREQUAL "d3cc34141a1ecdbd6c50546e00d4f50c0ff037823a8272e0834c6fe9c04e9014")
  message(FATAL_ERROR "The pinned JUCE VST3 host parameter hook needs review.")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_qnd_juce_vst3}")
file(READ "${_qnd_juce_vst3}" _qnd_vst3_source)
string(REPLACE "namespace juce\n{"
  "namespace qnd {\nbool isQndHostParameter (const juce::AudioProcessorParameter&) noexcept;\nvoid flushQndHostParameters (juce::AudioProcessor&) noexcept;\n}\n\nnamespace juce\n{"
  _qnd_vst3_source "${_qnd_vst3_source}")
string(REPLACE "    void paramChanged (Steinberg::int32 parameterIndex, Vst::ParamID vstParamId, double newValue)"
  [=[    Vst::ParamValue PLUGIN_API getParamNormalized (Vst::ParamID id) override
    {
        if (audioProcessor != nullptr)
            if (auto* param = audioProcessor->getParamForVSTParamID (id))
                if (qnd::isQndHostParameter (*param))
                    return param->getValue();
        return EditController::getParamNormalized (id);
    }

    void paramChanged (Steinberg::int32 parameterIndex, Vst::ParamID vstParamId, double newValue)]=]
  _qnd_vst3_source "${_qnd_vst3_source}")
string(REPLACE "            flags |= pluginShouldBeMarkedDirtyFlag;"
  "            flags |= pluginShouldBeMarkedDirtyFlag | Vst::kParamValuesChanged;"
  _qnd_vst3_source "${_qnd_vst3_source}")
string(REPLACE "            if (! approximatelyEqual (v, valueNormalized))"
  "            if (! approximatelyEqual (v, valueNormalized)\n                || (! owner.vst3IsPlaying && qnd::isQndHostParameter (param)\n                    && ! approximatelyEqual (v, static_cast<double> (param.getValue()))))"
  _qnd_vst3_source "${_qnd_vst3_source}")
string(REPLACE "            else jassertfalse;\n        }\n\n        if (auto* changes = data.outputParameterChanges)"
  "            else jassertfalse;\n        }\n        else if (data.inputParameterChanges != nullptr)\n        {\n            qnd::flushQndHostParameters (*pluginInstance);\n        }\n\n        if (auto* changes = data.outputParameterChanges)"
  _qnd_vst3_source "${_qnd_vst3_source}")
set(_qnd_vst3_wrapper "${CMAKE_CURRENT_BINARY_DIR}/generated/QndJuceVst3.cpp")
file(CONFIGURE OUTPUT "${_qnd_vst3_wrapper}" CONTENT "${_qnd_vst3_source}" @ONLY)
get_target_property(_qnd_vst3_sources juce_audio_plugin_client_VST3 INTERFACE_SOURCES)
if(NOT _qnd_juce_vst3 IN_LIST _qnd_vst3_sources)
  message(FATAL_ERROR "Expected the pinned wrapper on the JUCE VST3 target.")
endif()
list(REMOVE_ITEM _qnd_vst3_sources "${_qnd_juce_vst3}")
list(APPEND _qnd_vst3_sources "${_qnd_vst3_wrapper}")
set_property(TARGET juce_audio_plugin_client_VST3 PROPERTY INTERFACE_SOURCES "${_qnd_vst3_sources}")

target_sources(ROMneziaDesignerQnD PRIVATE
  src/GeneratedLibrary.cpp src/CanvasFullLibrary.cpp
  src/VirtualGenerated.cpp src/Vsc32ControlProjection.cpp
  src/BackendLibrary.cpp src/BackendEffects.cpp src/LegacyBackends.cpp src/OutputProtection.cpp src/VscMapping.cpp src/ScvaMapping.cpp
  src/PluginProcessor.cpp src/PluginEditor.cpp src/PatchBrowserModel.cpp src/AboutPanel.cpp src/DebugReport.cpp src/DebugReportPanel.cpp src/PatchControls.cpp)
if(QND_ENABLE_MOODX_PSX)
  target_sources(ROMneziaDesignerQnD PRIVATE src/PsxReverb.cpp)
endif()
target_link_libraries(ROMneziaDesignerQnD PUBLIC qnd::mit_effects
  PRIVATE QndStudy76Resources QndProgramBankResources QndConsoleResources)
target_include_directories(ROMneziaDesignerQnD PRIVATE "${QND_NATIVE_VSC_DIR}")
file(GLOB QND_CONTROL_INPUTS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/scripts/Prepare-*.py" "${CMAKE_CURRENT_SOURCE_DIR}/src/*Controls*" "${CMAKE_CURRENT_SOURCE_DIR}/src/*Mapping*" "${CMAKE_CURRENT_SOURCE_DIR}/src/ScvaDrum*" "${CMAKE_CURRENT_SOURCE_DIR}/src/QndPlaybackWave.inc" "${CMAKE_CURRENT_SOURCE_DIR}/src/LegacyBackends.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/src/NativeVscShape*.inc")
file(GLOB_RECURSE QND_NATIVE_CONTROL_INPUTS CONFIGURE_DEPENDS
  "${QND_RESEARCH_ROOT}/engine/backends/sc88/src/*" "${QND_RESEARCH_ROOT}/engine/backends/gm98/src/*"
  "${QND_RESEARCH_ROOT}/third_party/munt/mt32emu/src/*" "${QND_RESEARCH_ROOT}/third_party/emusc/libemusc/src/*")
list(APPEND QND_CONTROL_INPUTS ${QND_NATIVE_CONTROL_INPUTS} "${CMAKE_CURRENT_SOURCE_DIR}/src/EmuscRealtime.h" "${CMAKE_CURRENT_SOURCE_DIR}/src/BackendLibrary.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/src/Gm98Pitch.h" "${CMAKE_CURRENT_SOURCE_DIR}/src/Gm98Volume.h")
list(APPEND QND_CONTROL_INPUTS "${CMAKE_CURRENT_SOURCE_DIR}/src/NativeVscControlEvidence.h"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/NativeVscControlEvidence.inc")
list(APPEND QND_CONTROL_INPUTS "${CMAKE_CURRENT_SOURCE_DIR}/src/ScvaControlEvidence.h"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/ScvaControlEvidence.inc")
list(APPEND QND_CONTROL_INPUTS "${CMAKE_CURRENT_SOURCE_DIR}/src/ScvaVoiceAbort.h")
list(APPEND QND_CONTROL_INPUTS "${QND_CANVAS_MAP}"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/CanvasGenerated.h" "${CMAKE_CURRENT_SOURCE_DIR}/src/CanvasGenerated.inc"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/CanvasControlCodec.h" "${CMAKE_CURRENT_SOURCE_DIR}/src/CanvasControlCodec.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/CanvasFullControlCodec.h" "${CMAKE_CURRENT_SOURCE_DIR}/src/CanvasFullControlCodec.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/CanvasFullProjection.h" "${CMAKE_CURRENT_SOURCE_DIR}/src/CanvasFullProjection.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/CanvasFullLibrary.h" "${CMAKE_CURRENT_SOURCE_DIR}/src/CanvasFullLibrary.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/CanvasSharedWavePool.h")
list(APPEND QND_CONTROL_INPUTS "${QND_VIRTUAL_MAP}"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/VirtualGenerated.h" "${CMAKE_CURRENT_SOURCE_DIR}/src/VirtualGenerated.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/Vsc32ControlProjection.h" "${CMAKE_CURRENT_SOURCE_DIR}/src/Vsc32ControlProjection.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/NativeVscDriverVoiceTables.h"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/NativeVscDriverSystemTables.h"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/NativeVscSnapshotPadding.inc"
  "${CMAKE_CURRENT_SOURCE_DIR}/scripts/Prepare-NativeVscDriverTables.py"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/NativeVscGeneratedPcm.h" "${CMAKE_CURRENT_SOURCE_DIR}/src/NativeVscGeneratedTvf.h")
file(GLOB_RECURSE QND_CURRENT_VSC_INPUTS CONFIGURE_DEPENDS
  "${QND_NATIVE_ROOT}/engine/adel/include/*" "${QND_NATIVE_ROOT}/engine/adel/src/*"
  "${QND_NATIVE_ROOT}/engine/backends/vsc32/include/*" "${QND_NATIVE_ROOT}/engine/backends/vsc32/src/*"
  "${QND_NATIVE_ROOT}/engine/backends/vsc32/data/native-tables/*")
if(QND_VSC_OWNER_VOICE_TABLES)
  list(FILTER QND_CURRENT_VSC_INPUTS EXCLUDE REGEX
    "/vsc32_native_(program_map|tvf_gain_tables|lookup_tables|tva_tables|lfo_tables|lfo_(period|phase|pitch)_table|tvf_base_tables)[.]inc$")
elseif(NOT QND_VSC_STATIC_FALLBACKS)
  list(FILTER QND_CURRENT_VSC_INPUTS EXCLUDE REGEX "/vsc32_native_(program_map|tvf_gain_tables)[.]inc$")
endif()
list(APPEND QND_CONTROL_INPUTS ${QND_CURRENT_VSC_INPUTS}
  "${CMAKE_CURRENT_SOURCE_DIR}/config/native-vsc32-inputs.json"
  "${QND_NATIVE_ROOT}/engine/adel/CMakeLists.txt"
  "${QND_NATIVE_ROOT}/engine/backends/vsc32/CMakeLists.txt")
if(QND_ENABLE_MU10_EVIDENCE_BACKEND)
  list(APPEND QND_CONTROL_INPUTS ${QND_MU10_BACKEND_INPUTS}
    ${QND_MU10_COMPONENT_INPUTS} ${QND_MU10_ROW_STAGE_INPUTS}
    ${QND_MU10_THRESHOLD_INPUTS} ${QND_MU10_THRESHOLD_SOURCE_INPUTS}
    ${QND_MU10_WAVE_CANDIDATE_INPUTS}
    "${QND_MU10_CANDIDATE_RECEIPT}"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/mu10/threshold_source.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/mu10/threshold_source.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/mu10/wave_address_candidate.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/mu10/wave_address_candidate.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/mu10/rom_voice_data_candidate.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/mu10/rom_voice_data_candidate.c")
endif()
if(QND_ENABLE_MU10_OBOE_BACKEND)
  list(APPEND QND_CONTROL_INPUTS "${_qnd_mu10_oboe_lock}" ${_qnd_mu10_oboe_inputs})
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${QND_CONTROL_INPUTS})
# This provenance value describes the input bytes, independent of their checkout paths.
set(QND_CONTROL_HASHES)
foreach(QND_CONTROL_INPUT IN LISTS QND_CONTROL_INPUTS)
  file(SHA256 "${QND_CONTROL_INPUT}" QND_INPUT_SHA)
  list(APPEND QND_CONTROL_HASHES "${QND_INPUT_SHA}")
endforeach()
list(SORT QND_CONTROL_HASHES)
list(JOIN QND_CONTROL_HASHES "" QND_CONTROL_DIGEST)
string(SHA256 QND_CONTROL_DIGEST "${QND_CONTROL_DIGEST}")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/generated/PatchControlBuild.h" "#pragma once\nnamespace qnd { inline constexpr const char* patchControlBuildFingerprint=\"${QND_CONTROL_DIGEST}\"; }\n")
target_include_directories(ROMneziaDesignerQnD PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated" "${CMAKE_CURRENT_BINARY_DIR}/dependencies")

# Optional owner-local numeric artwork. Never copy the original font into the
# source tree or assume its redistribution terms match the four OFL families.
set(QND_LOCAL_RPG_NUMERIC_FONT "" CACHE FILEPATH "Owner-local RM2000.fon for the compact peak readout")
if(NOT QND_ENABLE_HISTORICAL_GLYPH_ARTWORK AND QND_LOCAL_RPG_NUMERIC_FONT)
  message(FATAL_ERROR "Clear QND_LOCAL_RPG_NUMERIC_FONT for a build without historical glyph artwork.")
endif()
set(_qnd_rpg_header "${CMAKE_CURRENT_BINARY_DIR}/generated/QndRpgNumericData.h")
if(QND_LOCAL_RPG_NUMERIC_FONT)
  execute_process(COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/Preview-RpgReadout.py"
    --font-file "${QND_LOCAL_RPG_NUMERIC_FONT}"
    --output "${CMAKE_CURRENT_BINARY_DIR}/generated/rpg-numeric.local.json"
    --header "${_qnd_rpg_header}" RESULT_VARIABLE _qnd_rpg_result)
  if(NOT _qnd_rpg_result EQUAL 0)
    message(FATAL_ERROR "Owner-local RM2000 numeric extraction failed")
  endif()
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${QND_LOCAL_RPG_NUMERIC_FONT}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/Preview-RpgReadout.py"
    "${CMAKE_CURRENT_SOURCE_DIR}/scripts/Extract-RpgBracketGlyphs.py")
else()
  file(REMOVE "${_qnd_rpg_header}" "${CMAKE_CURRENT_BINARY_DIR}/generated/rpg-numeric.local.json")
endif()
target_include_directories(ROMneziaDesignerQnD PUBLIC src)
target_compile_definitions(ROMneziaDesignerQnD PUBLIC
  JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0
  QND_ENABLE_MOODX_PSX=$<BOOL:${QND_ENABLE_MOODX_PSX}>
  QND_ENABLE_HISTORICAL_GLYPH_ARTWORK=$<BOOL:${QND_ENABLE_HISTORICAL_GLYPH_ARTWORK}>
  QND_ENABLE_MASTER_SEAL_ARTWORK=$<BOOL:${QND_ENABLE_MASTER_SEAL_ARTWORK}>
  QND_ENABLE_SUPPLIED_COIN_ARTWORK=$<BOOL:${QND_ENABLE_SUPPLIED_COIN_ARTWORK}>
  QND_HOST_PLUGIN_NAME="${QND_HOST_PLUGIN_NAME}"
  QND_VERSION_LABEL="${ROMNEZIA_VERSION_LABEL}")
if(QND_EMBED_OWNER_MEDIA_DEFAULTS)
  target_compile_definitions(ROMneziaDesignerQnD PUBLIC
    QND_DEFAULT_MEDIA_DIR="${QND_OWNER_MEDIA}"
    QND_DEFAULT_SC55_DIR="${QND_OWNER_SC55}"
    QND_DEFAULT_VSC_MODULE="${QND_OWNER_VSC_MODULE}"
    QND_DEFAULT_ASSET_DIR="${QND_OWNER_ASSETS}")
endif()
target_link_libraries(ROMneziaDesignerQnD PUBLIC
  QndBrandResources QndFontResources QndFaderResources
  qnd_native_vsc32 gehenna::adel_vsc32 gehenna::adel_gm98 qnd_emusc MT32Emu::mt32emu
  juce::juce_audio_utils juce::juce_dsp juce::juce_cryptography
  juce::juce_recommended_config_flags romnezia::project_options)
if(QND_USER_MANUAL_PDF)
  set(_qnd_manual_pdf "${CMAKE_CURRENT_BINARY_DIR}/manual/qnd-user-manual.pdf")
  configure_file("${QND_USER_MANUAL_PDF}" "${_qnd_manual_pdf}" COPYONLY)
  juce_add_binary_data(QndManualResources HEADER_NAME QndManualData.h NAMESPACE QndManualData
    SOURCES "${_qnd_manual_pdf}")
  target_compile_definitions(ROMneziaDesignerQnD PRIVATE QND_HAS_USER_MANUAL=1)
  target_link_libraries(ROMneziaDesignerQnD PRIVATE QndManualResources)
endif()
if(QND_ENABLE_MU10_EVIDENCE_BACKEND)
  set(QND_MU10_EVIDENCE_SELECTOR_ROW_HEADER "" CACHE STRING
    "Selector-row header from the optional, separately supplied MU-10 evidence checkout")
  if(NOT QND_MU10_EVIDENCE_SELECTOR_ROW_HEADER)
    message(FATAL_ERROR "Set QND_MU10_EVIDENCE_SELECTOR_ROW_HEADER for the optional evidence backend.")
  endif()
  target_compile_definitions(ROMneziaDesignerQnD PRIVATE
    QND_HAS_MU10_EVIDENCE_BACKEND=1
    QND_MU10_EVIDENCE_SELECTOR_ROW_HEADER="${QND_MU10_EVIDENCE_SELECTOR_ROW_HEADER}")
  target_link_libraries(ROMneziaDesignerQnD PRIVATE
    gehenna::adel_mu10 romnezia_mu10_note_path_c582_candidate_c
    romnezia_mu10_selected_row_stage_c romnezia_mu10_selector_threshold_c
    qnd_mu10_threshold_source qnd_mu10_wave_candidate
    qnd_mu10_rom_voice_data_candidate)
endif()
if(QND_ENABLE_MU10_OBOE_BACKEND)
  target_compile_definitions(ROMneziaDesignerQnD PRIVATE QND_HAS_MU10_OBOE_BACKEND=1)
  if(QND_EMBED_OWNER_MEDIA_DEFAULTS)
    target_compile_definitions(ROMneziaDesignerQnD PRIVATE QND_DEFAULT_MU10_DIR="${QND_MU10_EVIDENCE_ROOT}")
  endif()
  target_link_libraries(ROMneziaDesignerQnD PRIVATE
    romnezia_mu10_experimental)
endif()
option(QND_BUILD_TESTS "Build local instrument integration checks" ON)
option(QND_BUILD_SETUP_TOOLS "Build the native projector used by Windows setup" OFF)
if(QND_BUILD_TESTS OR QND_BUILD_SETUP_TOOLS)
  juce_add_console_app(QndSc55CacheProjection PRODUCT_NAME "QnD SC-55 cache projection")
  target_sources(QndSc55CacheProjection PRIVATE scripts/native/Sc55CacheProjection.cpp)
  target_compile_definitions(QndSc55CacheProjection PRIVATE
    QND_SETUP_HAS_OBOE=$<BOOL:${QND_ENABLE_MU10_OBOE_BACKEND}>)
  target_link_libraries(QndSc55CacheProjection PRIVATE ROMneziaDesignerQnD)
endif()
if(QND_BUILD_TESTS)
  enable_testing()
  add_executable(QndStandaloneSettingsTests tests/StandaloneSettingsTests.cpp src/StandaloneSettings.cpp)
  target_include_directories(QndStandaloneSettingsTests PRIVATE src)
  target_link_libraries(QndStandaloneSettingsTests PRIVATE juce::juce_data_structures romnezia::project_options)
  add_test(NAME QnD.StandaloneSettings COMMAND QndStandaloneSettingsTests
    "${CMAKE_CURRENT_BINARY_DIR}/standalone-settings-tests")
  add_executable(QndDuetChorusTests tests/StudioChorusTests.cpp)
  target_include_directories(QndDuetChorusTests PRIVATE src)
  target_compile_features(QndDuetChorusTests PRIVATE cxx_std_20)
  add_test(NAME QnD.DuetChorus.NativeStereo COMMAND QndDuetChorusTests)
  if(QND_BUILD_ENV90_TVA_SLICE)
    add_subdirectory(tests/env90)
  endif()
  include(cmake/BoundedFindingsPolicy.cmake)
  qnd_verify_bounded_reference_inputs("${CMAKE_CURRENT_SOURCE_DIR}")
  set(_qnd_bounded_candidate_args)
  foreach(_candidate IN LISTS QND_BOUNDED_FINDINGS_CANDIDATES)
    list(APPEND _qnd_bounded_candidate_args "-D${_candidate}=${${_candidate}}")
  endforeach()
  add_test(NAME QnD.BoundedFindingsPolicy COMMAND "${CMAKE_COMMAND}"
    "-DQND_SOURCE_ROOT=${CMAKE_CURRENT_SOURCE_DIR}" ${_qnd_bounded_candidate_args}
    -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/BoundedFindingsPolicy.cmake")
  add_test(NAME QnD.BoundedFindingsPolicy.Negative COMMAND "${Python3_EXECUTABLE}" -B
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_bounded_findings_policy.py"
    --root "${CMAKE_CURRENT_SOURCE_DIR}" --scratch "${CMAKE_CURRENT_BINARY_DIR}/bounded-findings-policy"
    --cmake "${CMAKE_COMMAND}")
  set(_qnd_sc55_reference "${CMAKE_CURRENT_BINARY_DIR}/sc55-native-findings/Sc55NativeReference.h")
  execute_process(COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/scripts/Prepare-Sc55NativeFindings.py"
    "${CMAKE_CURRENT_SOURCE_DIR}" "${_qnd_sc55_reference}"
    COMMAND_ERROR_IS_FATAL ANY)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/scripts/Prepare-Sc55NativeFindings.py")
  add_executable(QndSc55NativeFindingsTests tests/Sc55NativeFindingsTests.cpp "${_qnd_sc55_reference}")
  target_include_directories(QndSc55NativeFindingsTests PRIVATE src "${CMAKE_CURRENT_BINARY_DIR}/sc55-native-findings")
  target_link_libraries(QndSc55NativeFindingsTests PRIVATE qnd_emusc)
  add_test(NAME QnD.Sc55NativeFindings COMMAND "${CMAKE_COMMAND}"
    "-DQND_SC55_ROOT=${QND_OWNER_SC55}" "-DQND_SC55_TEST=$<TARGET_FILE:QndSc55NativeFindingsTests>"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/RunSc55NativeFindings.cmake")
  if(QND_ENABLE_MU10_EVIDENCE_BACKEND)
    add_executable(QndMu10EvidenceTests tests/Mu10EvidenceTests.cpp)
    target_link_libraries(QndMu10EvidenceTests PRIVATE
      ROMneziaDesignerQnD gehenna::mu10_core
      romnezia_mu10_note_path_c582_candidate_c
      romnezia_mu10_selector_threshold_c qnd_mu10_threshold_source
      qnd_mu10_wave_candidate qnd_mu10_rom_voice_data_candidate)
    add_test(NAME QnD.Mu10EvidenceRejectedWithoutPair
      COMMAND QndMu10EvidenceTests)
    if(QND_MU10_EVIDENCE_ROOT)
      add_test(NAME QnD.Mu10EvidenceExactOwnerPair
        COMMAND QndMu10EvidenceTests "${QND_MU10_EVIDENCE_ROOT}")
    endif()
  endif()
  if(QND_ENABLE_MU10_OBOE_BACKEND)
    juce_add_console_app(QndMu10OboeTests PRODUCT_NAME "QnD bounded MU-10 Oboe checks")
    target_sources(QndMu10OboeTests PRIVATE tests/Mu10OboeTests.cpp)
    target_link_libraries(QndMu10OboeTests PRIVATE
      ROMneziaDesignerQnD romnezia_mu10_experimental QndProgramBankResources)
    add_test(NAME QnD.Mu10Oboe COMMAND QndMu10OboeTests "${QND_OWNER_MEDIA}")
    set_tests_properties(QnD.Mu10Oboe PROPERTIES TIMEOUT 180)
  endif()
  if(QND_ENABLE_MOODX_PSX)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/reference/moodx/PsxReverb.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/reference/moodx/PsxReverb.h")
    file(SHA256 "${CMAKE_CURRENT_SOURCE_DIR}/tests/reference/moodx/PsxReverb.cpp" QND_PSX_ORACLE_CPP_SHA)
    file(SHA256 "${CMAKE_CURRENT_SOURCE_DIR}/tests/reference/moodx/PsxReverb.h" QND_PSX_ORACLE_H_SHA)
    if(NOT QND_PSX_ORACLE_CPP_SHA STREQUAL "449354d6aff34b8c03147ccbc724c10543bfe61d2e43253f999d7e5b6d877622"
        OR NOT QND_PSX_ORACLE_H_SHA STREQUAL "f81f4e93353454dc7fe1ae4bc970f79e55dce6d8a1c94a86ec8b5a8490ebcfa5")
      message(FATAL_ERROR "Frozen MooD-X PSX oracle changed; review source identity before testing")
    endif()
    add_executable(QndPsxEffectsTests tests/PsxEffectsTests.cpp src/PsxReverb.cpp tests/reference/moodx/PsxReverb.cpp)
    target_include_directories(QndPsxEffectsTests PRIVATE src)
    add_test(NAME QnD.PsxEffects COMMAND QndPsxEffectsTests)
  endif()
  add_executable(QndConsoleFxOffTests tests/ConsoleFxOffTests.cpp)
  target_include_directories(QndConsoleFxOffTests PRIVATE src)
  target_compile_definitions(QndConsoleFxOffTests PRIVATE QND_ENABLE_MOODX_PSX=0)
  add_test(NAME QnD.ConsoleFxOff COMMAND QndConsoleFxOffTests)
  add_executable(QndLushEffectsTests tests/LushEffectsTests.cpp)
  target_include_directories(QndLushEffectsTests PRIVATE src)
  add_test(NAME QnD.LushEffects COMMAND QndLushEffectsTests)
  add_executable(QndDmsynthEffectsTests tests/DmsynthEffectsTests.cpp)
  target_include_directories(QndDmsynthEffectsTests PRIVATE src tests)
  add_test(NAME QnD.DmsynthEffects COMMAND QndDmsynthEffectsTests)
  foreach(target QndLushEffectsTests QndDmsynthEffectsTests)
    target_compile_definitions(${target} PRIVATE QND_ENABLE_MOODX_PSX=$<BOOL:${QND_ENABLE_MOODX_PSX}>)
    if(QND_ENABLE_MOODX_PSX)
      target_sources(${target} PRIVATE src/PsxReverb.cpp)
    endif()
  endforeach()
  add_executable(QndCanvasEffectsTests tests/CanvasEffectsTests.cpp src/BackendEffects.cpp)
  target_include_directories(QndCanvasEffectsTests PRIVATE src)
  target_link_libraries(QndCanvasEffectsTests PRIVATE qnd::mit_effects)
  add_test(NAME QnD.CanvasEffects COMMAND QndCanvasEffectsTests)
  add_executable(QndBackendDriveTests tests/BackendDriveTests.cpp src/BackendEffects.cpp)
  target_include_directories(QndBackendDriveTests PRIVATE src)
  target_link_libraries(QndBackendDriveTests PRIVATE qnd::mit_effects)
  add_test(NAME QnD.BackendDrive COMMAND QndBackendDriveTests)
  add_executable(QndBackendEqualizerTests tests/BackendEqualizerTests.cpp src/BackendEffects.cpp)
  target_include_directories(QndBackendEqualizerTests PRIVATE src)
  target_link_libraries(QndBackendEqualizerTests PRIVATE qnd::mit_effects)
  add_test(NAME QnD.BackendEqualizer COMMAND QndBackendEqualizerTests)
  add_executable(QndBluePurpleLatencyTests tests/BluePurpleLatencyTests.cpp src/BackendEffects.cpp)
  target_include_directories(QndBluePurpleLatencyTests PRIVATE src)
  target_link_libraries(QndBluePurpleLatencyTests PRIVATE qnd::mit_effects)
  add_test(NAME QnD.BluePurpleLatency COMMAND QndBluePurpleLatencyTests)
  set_tests_properties(QnD.BluePurpleLatency PROPERTIES TIMEOUT 120)
  add_executable(QndBlueCallbackClockTests tests/BlueCallbackClockTests.cpp src/BackendEffects.cpp)
  target_include_directories(QndBlueCallbackClockTests PRIVATE src)
  target_link_libraries(QndBlueCallbackClockTests PRIVATE qnd::mit_effects)
  add_test(NAME QnD.BlueCallbackClock COMMAND QndBlueCallbackClockTests)
  set_tests_properties(QnD.BlueCallbackClock PROPERTIES TIMEOUT 180)
  foreach(blueCorePair IN ITEMS
      "TapeWarble2|QndMitTapeWarble2Tests"
      "TapeWarble2Acquisition|QndMitTapeWarble2AcquisitionTests"
      "TapeWarble2Stereo|QndMitTapeWarble2StereoTests")
    string(REPLACE "|" ";" blueCoreFields "${blueCorePair}")
    list(GET blueCoreFields 0 blueCoreName)
    list(GET blueCoreFields 1 blueCoreTarget)
    if(TARGET ${blueCoreTarget})
      add_test(NAME QnD.Mit${blueCoreName} COMMAND ${blueCoreTarget})
      set_tests_properties(QnD.Mit${blueCoreName} PROPERTIES TIMEOUT 60)
    endif()
  endforeach()
  file(SHA256 "${CMAKE_CURRENT_SOURCE_DIR}/dsp/tests/TapeWarble2DetectorHistoryNativeTests.cpp" QND_BLUE_HISTORY_TEST_SHA)
  if(NOT QND_BLUE_HISTORY_TEST_SHA STREQUAL "61b32fc77fcefe97ae94ebba885b511dccbfd144f276c8945d52be1f6cfbd41d")
    message(FATAL_ERROR "Frozen native detector-history golden test changed")
  endif()
  add_executable(QndMitTapeWarble2DetectorHistoryNativeTests dsp/tests/TapeWarble2DetectorHistoryNativeTests.cpp)
  target_include_directories(QndMitTapeWarble2DetectorHistoryNativeTests PRIVATE dsp)
  set_target_properties(QndMitTapeWarble2DetectorHistoryNativeTests PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED YES)
  if(MSVC)
    set_target_properties(QndMitTapeWarble2DetectorHistoryNativeTests PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
    target_compile_options(QndMitTapeWarble2DetectorHistoryNativeTests PRIVATE /fp:precise /utf-8)
  endif()
  add_test(NAME QnD.MitTapeWarble2DetectorHistoryNative COMMAND QndMitTapeWarble2DetectorHistoryNativeTests)
  set_tests_properties(QnD.MitTapeWarble2DetectorHistoryNative PROPERTIES TIMEOUT 30)
  add_executable(QndBlueNativeBytesTests tests/BlueNativeBytesTests.cpp)
  file(SHA256 "${CMAKE_CURRENT_SOURCE_DIR}/dsp/candidates/warble-purple-20261103/PurpleRealtime.h" QND_OCTAVER_PURPLE_SHA)
  if(NOT QND_OCTAVER_PURPLE_SHA STREQUAL "1cbbc769ad6c4d440df40484b80d3f999bb6a4a798222964444c58784f35f218")
    message(FATAL_ERROR "Frozen Octaver Purple core changed; review qualification before integration")
  endif()
  add_executable(QndOctaverPurpleTests tests/OctaverPurpleTests.cpp src/BackendEffects.cpp)
  target_include_directories(QndOctaverPurpleTests PRIVATE src)
  target_link_libraries(QndOctaverPurpleTests PRIVATE qnd::mit_effects)
  if(MSVC)
    set_target_properties(QndOctaverPurpleTests PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
    target_compile_options(QndOctaverPurpleTests PRIVATE /fp:strict /utf-8)
  endif()
  add_test(NAME QnD.OctaverPurple.Backend COMMAND QndOctaverPurpleTests --backend)
  set_tests_properties(QnD.OctaverPurple.Backend PROPERTIES TIMEOUT 180)
  if(QND_BLUE_NATIVE_OUTPUT_ROOT)
    add_test(NAME QnD.OctaverPurple.Native COMMAND "${Python3_EXECUTABLE}" -B
      "${CMAKE_CURRENT_SOURCE_DIR}/scripts/Verify-OctaverPurpleIntegration.py"
      --exe "$<TARGET_FILE:QndOctaverPurpleTests>" --outputs-root "${QND_BLUE_NATIVE_OUTPUT_ROOT}"
      --report "${CMAKE_CURRENT_BINARY_DIR}/octaver-native.json")
    set_tests_properties(QnD.OctaverPurple.Native PROPERTIES TIMEOUT 180)
  endif()
  target_link_libraries(QndBlueNativeBytesTests PRIVATE qnd::mit_effects)
  if(MSVC)
    set_target_properties(QndBlueNativeBytesTests PROPERTIES
      MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
    target_compile_options(QndBlueNativeBytesTests PRIVATE /fp:precise /utf-8)
  endif()
  set(QND_BLUE_NATIVE_OUTPUT_ROOT "" CACHE PATH "Read-only retained native Blue qualification inputs; tests only")
  if(QND_BLUE_NATIVE_OUTPUT_ROOT)
    add_test(NAME QnD.BlueNativeBytes COMMAND "${Python3_EXECUTABLE}" -B
      "${CMAKE_CURRENT_SOURCE_DIR}/scripts/Verify-BlueNativeIntegration.py"
      --harness "$<TARGET_FILE:QndBlueNativeBytesTests>"
      --outputs-root "${QND_BLUE_NATIVE_OUTPUT_ROOT}")
    set_tests_properties(QnD.BlueNativeBytes PROPERTIES TIMEOUT 120)
  endif()
  if(WIN32)
    add_executable(QndPurpleRackTests tests/PurpleRackTests.cpp src/BackendEffects.cpp)
    target_include_directories(QndPurpleRackTests PRIVATE src)
    target_link_libraries(QndPurpleRackTests PRIVATE qnd::mit_effects)
    if(MSVC)
      target_compile_options(QndPurpleRackTests PRIVATE /fp:strict)
    endif()
    set(QND_PURPLE_REFERENCE "" CACHE FILEPATH "Local hash-qualified authored Purple adapter test DLL; never a product dependency")
    if(QND_PURPLE_REFERENCE)
      file(SHA256 "${QND_PURPLE_REFERENCE}" QND_PURPLE_REFERENCE_SHA)
      if(NOT QND_PURPLE_REFERENCE_SHA STREQUAL "848e8780ac7b6f99920cad7341ff9b7e9809a389a5b3748bba6f9c75c1e875e5")
        message(FATAL_ERROR "Qualified Purple adapter test binary changed")
      endif()
      add_test(NAME QnD.PurpleRack COMMAND QndPurpleRackTests "${QND_PURPLE_REFERENCE}")
      set_tests_properties(QnD.PurpleRack PROPERTIES TIMEOUT 120)
    endif()
  endif()
  add_executable(QndOutputMeterTests tests/OutputMeterTests.cpp)
  target_include_directories(QndOutputMeterTests PRIVATE src)
  add_test(NAME QnD.OutputMeter COMMAND QndOutputMeterTests)
  juce_add_console_app(QndShimmerControlTests PRODUCT_NAME "QnD Shimmer control checks")
  configure_file(tests/fixtures/output-limiter-enabled-20261109.txt
    "${CMAKE_CURRENT_BINARY_DIR}/limiter-enabled-golden.txt" COPYONLY)
  configure_file(tests/fixtures/original-chorus-return-default-20261111.txt
    "${CMAKE_CURRENT_BINARY_DIR}/chorus-return-golden.txt" COPYONLY)
  target_sources(QndShimmerControlTests PRIVATE tests/ShimmerControlTests.cpp)
  target_compile_definitions(QndShimmerControlTests PRIVATE JUCE_PLUGINHOST_VST3=1)
  target_link_libraries(QndShimmerControlTests PRIVATE ROMneziaDesignerQnD)
  add_test(NAME QnD.ShimmerControls COMMAND QndShimmerControlTests)
  add_test(NAME QnD.LatencyHostReentry COMMAND QndShimmerControlTests --latency-reentry)
  set_tests_properties(QnD.LatencyHostReentry PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE)
  add_test(NAME QnD.IntegrationVST3 COMMAND QndShimmerControlTests --integration-vst3 "$<TARGET_FILE_DIR:ROMneziaDesignerQnD_VST3>/../..")
  set_tests_properties(QnD.IntegrationVST3 PROPERTIES TIMEOUT 240 RUN_SERIAL TRUE)
  if(WIN32)
    juce_add_console_app(QndVst3UnloadTests PRODUCT_NAME "QnD VST3 unload checks")
    target_sources(QndVst3UnloadTests PRIVATE tests/Vst3UnloadTests.cpp)
    target_compile_definitions(QndVst3UnloadTests PRIVATE JUCE_PLUGINHOST_VST3=1)
    target_link_libraries(QndVst3UnloadTests PRIVATE ROMneziaDesignerQnD)
    add_dependencies(QndVst3UnloadTests ROMneziaDesignerQnD_VST3)
    add_test(NAME QnD.VST3Unload COMMAND QndVst3UnloadTests "$<TARGET_FILE_DIR:ROMneziaDesignerQnD_VST3>/../..")
    set_tests_properties(QnD.VST3Unload PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE)
  endif()
  add_test(NAME QnD.OutputLimiter.EnabledReference COMMAND QndShimmerControlTests --limiter-reference-check)
  add_test(NAME QnD.OutputLimiter.Bypass COMMAND QndShimmerControlTests --limiter-bypass-check)
  add_test(NAME QnD.OutputLimiter.Maximizer COMMAND QndShimmerControlTests --maximizer-check)
  add_test(NAME QnD.OriginalChorus.DefaultReference COMMAND QndShimmerControlTests --chorus-return-reference-check)
  add_test(NAME QnD.OriginalChorus.Return COMMAND QndShimmerControlTests --chorus-return-check)
  add_test(NAME QnD.DuetChorus.Master COMMAND QndShimmerControlTests --duet-master-check)
  set_tests_properties(QnD.OriginalChorus.DefaultReference QnD.OriginalChorus.Return PROPERTIES TIMEOUT 90 RUN_SERIAL TRUE)
  set_tests_properties(QnD.OutputLimiter.EnabledReference QnD.OutputLimiter.Bypass QnD.OutputLimiter.Maximizer PROPERTIES TIMEOUT 90 RUN_SERIAL TRUE)
  add_test(NAME QnD.EffectsRack COMMAND QndShimmerControlTests --effects-rack)
  add_test(NAME QnD.MasterEQ COMMAND QndShimmerControlTests --master-eq)
  add_test(NAME QnD.MasterEQUI COMMAND QndShimmerControlTests --master-eq-ui)
  add_test(NAME QnD.MasterEQVST3 COMMAND QndShimmerControlTests --master-eq
    "$<TARGET_FILE_DIR:ROMneziaDesignerQnD_VST3>/../..")
  set_tests_properties(QnD.MasterEQ QnD.MasterEQUI QnD.MasterEQVST3 PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE)
  add_test(NAME QnD.EffectRoutes COMMAND QndShimmerControlTests --effect-routes)
  add_test(NAME QnD.EffectFocus COMMAND QndShimmerControlTests --effect-focus)
  add_test(NAME QnD.PurpleState COMMAND QndShimmerControlTests --purple-state)
  add_test(NAME QnD.CallbackClock COMMAND QndShimmerControlTests --callback-clock)
  add_test(NAME QnD.OctaverPurple.Processor COMMAND QndShimmerControlTests --octaver)
  set_tests_properties(QnD.OctaverPurple.Processor PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE)
  set_tests_properties(QnD.CallbackClock PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE)
  set_tests_properties(QnD.PurpleState PROPERTIES TIMEOUT 90 RUN_SERIAL TRUE)
  set_tests_properties(QnD.EffectFocus PROPERTIES TIMEOUT 90 RUN_SERIAL TRUE)
  set_tests_properties(QnD.EffectRoutes PROPERTIES TIMEOUT 300 RUN_SERIAL TRUE)
  add_test(NAME QnD.EffectsRackUI COMMAND QndShimmerControlTests --effects-rack-ui)
  add_test(NAME QnD.RowsRackUI COMMAND QndShimmerControlTests --rows-rack)
  set_tests_properties(QnD.RowsRackUI PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE)
  set(QND_ROWS_RACK_BASELINE "${CMAKE_CURRENT_BINARY_DIR}/../build-v0.4.40/ROMneziaDesignerQnD_artefacts/Release/VST3/ROMneziaDesignerQnD.vst3")
  if(EXISTS "${QND_ROWS_RACK_BASELINE}")
    add_test(NAME QnD.RowsRackLegacyVST3 COMMAND QndShimmerControlTests --rows-rack-vst3-compat
      "${QND_ROWS_RACK_BASELINE}"
      "${CMAKE_CURRENT_BINARY_DIR}/ROMneziaDesignerQnD_artefacts/$<CONFIG>/VST3/ROMneziaDesignerQnD.vst3")
    set_tests_properties(QnD.RowsRackLegacyVST3 PROPERTIES TIMEOUT 240 RUN_SERIAL TRUE)
  endif()
  set_tests_properties(QnD.EffectsRackUI PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE)
  set_tests_properties(QnD.EffectsRack PROPERTIES TIMEOUT 180)
  add_test(NAME QnD.EffectsRackVST3 COMMAND QndShimmerControlTests --effects-rack-vst3
    "$<TARGET_FILE_DIR:ROMneziaDesignerQnD_VST3>/../..")
  set_tests_properties(QnD.EffectsRackVST3 PROPERTIES TIMEOUT 180)
  add_test(NAME QnD.ShimmerControlsVST3 COMMAND QndShimmerControlTests --vst3
    "$<TARGET_FILE_DIR:ROMneziaDesignerQnD_VST3>/../..")
  add_test(NAME QnD.OctaverPurple.VST3 COMMAND QndShimmerControlTests --octaver-vst3
    "$<TARGET_FILE_DIR:ROMneziaDesignerQnD_VST3>/../..")
  set_tests_properties(QnD.OctaverPurple.VST3 PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE)
  if(TARGET QndMitBoundedShimmerTests)
    add_test(NAME QnD.MitBoundedShimmer COMMAND QndMitBoundedShimmerTests)
  endif()
  # dsp is added before product testing is enabled. Register only the eight
  # admitted cores here; parked research diagnostics are not release gates.
  foreach(corePair IN ITEMS
      "DriveCabinet|QndMitDriveTests" "Equalizer|QndMitEqTests"
      "RussianFuzz|QndMitFuzzTests" "CharacterChorus|QndMitChorusTests"
      "TempoEcho|QndMitEchoTests" "FetCompressor|QndMitFetTests" "LongHall|QndMitHallTests")
    string(REPLACE "|" ";" coreFields "${corePair}")
    list(GET coreFields 0 coreName)
    list(GET coreFields 1 coreTarget)
    if(TARGET ${coreTarget})
      add_test(NAME QnD.Mit${coreName} COMMAND ${coreTarget})
      set_tests_properties(QnD.Mit${coreName} PROPERTIES TIMEOUT 180)
    endif()
  endforeach()
  add_executable(QndScvaVoiceAbortTests tests/ScvaVoiceAbortTests.cpp)
  target_include_directories(QndScvaVoiceAbortTests PRIVATE src)
  add_test(NAME QnD.ScvaVoiceAbort COMMAND QndScvaVoiceAbortTests)
  if(WIN32)
    juce_add_console_app(QndScvaVoiceAbortIntegrationTests PRODUCT_NAME "QnD SCVA abort lifecycle checks")
    target_sources(QndScvaVoiceAbortIntegrationTests PRIVATE tests/ScvaVoiceAbortIntegrationTests.cpp)
    target_link_libraries(QndScvaVoiceAbortIntegrationTests PRIVATE ROMneziaDesignerQnD)
    add_test(NAME QnD.ScvaVoiceAbortIntegration COMMAND QndScvaVoiceAbortIntegrationTests)
    set_tests_properties(QnD.ScvaVoiceAbortIntegration PROPERTIES TIMEOUT 180)
    juce_add_console_app(QndScvaVoiceAbortPerformanceTests PRODUCT_NAME "QnD SCVA callback diagnostics")
    target_sources(QndScvaVoiceAbortPerformanceTests PRIVATE tests/ScvaVoiceAbortPerformanceTests.cpp)
    target_link_libraries(QndScvaVoiceAbortPerformanceTests PRIVATE ROMneziaDesignerQnD)
    # Routine CTest checks safety; hardware-dependent timing is reviewed through
    # matched baseline/candidate matrices, not a machine-speed assertion.
    add_test(NAME QnD.ScvaVoiceAbortCallbackSafety COMMAND QndScvaVoiceAbortPerformanceTests
      48000 64 2 churn 1 "${CMAKE_CURRENT_BINARY_DIR}/qnd-scva-abort-callback-smoke.csv")
    set_tests_properties(QnD.ScvaVoiceAbortCallbackSafety PROPERTIES TIMEOUT 120)
  endif()
  juce_add_console_app(QndMemoryPlaybackTests PRODUCT_NAME "QnD compact playback checks")
  target_sources(QndMemoryPlaybackTests PRIVATE tests/MemoryPlaybackTests.cpp)
  target_compile_definitions(QndMemoryPlaybackTests PRIVATE JUCE_PLUGINHOST_VST3=1)
  target_link_libraries(QndMemoryPlaybackTests PRIVATE ROMneziaDesignerQnD)
  add_test(NAME QnD.MemoryPlayback COMMAND QndMemoryPlaybackTests)
  juce_add_console_app(QndMemoryProcessTests PRODUCT_NAME "QnD process memory measurements")
  target_sources(QndMemoryProcessTests PRIVATE tests/MemoryProcessTests.cpp)
  target_link_libraries(QndMemoryProcessTests PRIVATE ROMneziaDesignerQnD psapi)
  juce_add_console_app(QndMemoryAccountingTests PRODUCT_NAME "QnD retained playback accounting")
  target_sources(QndMemoryAccountingTests PRIVATE tests/MemoryAccountingTests.cpp)
  target_link_libraries(QndMemoryAccountingTests PRIVATE ROMneziaDesignerQnD)
  add_test(NAME QnD.MemoryAccounting COMMAND QndMemoryAccountingTests)
  juce_add_console_app(QndLayerPolarityTests PRODUCT_NAME "QnD layer polarity checks")
  target_sources(QndLayerPolarityTests PRIVATE tests/LayerPolarityTests.cpp)
  target_compile_definitions(QndLayerPolarityTests PRIVATE JUCE_PLUGINHOST_VST3=1)
  target_link_libraries(QndLayerPolarityTests PRIVATE ROMneziaDesignerQnD)
  add_test(NAME QnD.LayerPolarity COMMAND QndLayerPolarityTests)
  juce_add_console_app(QndDebugReportTests PRODUCT_NAME "QnD debug report checks")
  target_sources(QndDebugReportTests PRIVATE tests/DebugReportTests.cpp)
  target_compile_definitions(QndDebugReportTests PRIVATE JUCE_PLUGINHOST_VST3=1)
  target_link_libraries(QndDebugReportTests PRIVATE ROMneziaDesignerQnD)
  add_test(NAME QnD.DebugReports COMMAND QndDebugReportTests)
  add_test(NAME QnD.DebugReportsVST3 COMMAND QndDebugReportTests --vst3
    "$<TARGET_FILE_DIR:ROMneziaDesignerQnD_VST3>/../..")
  add_test(NAME QnD.LayerPolarityVST3 COMMAND QndLayerPolarityTests --vst3
    "${CMAKE_CURRENT_BINARY_DIR}/ROMneziaDesignerQnD_artefacts/$<CONFIG>/VST3/ROMneziaDesignerQnD.vst3")
  juce_add_console_app(QndNativeVscIntegrationTests PRODUCT_NAME "QnD native VSC integration checks")
  target_sources(QndNativeVscIntegrationTests PRIVATE tests/NativeVscIntegrationTests.cpp)
  target_compile_definitions(QndNativeVscIntegrationTests PRIVATE JUCE_PLUGINHOST_VST3=1)
  target_link_libraries(QndNativeVscIntegrationTests PRIVATE ROMneziaDesignerQnD qnd_native_vsc32_reference)
  add_test(NAME QnD.NativeVscIntegration COMMAND QndNativeVscIntegrationTests)
  add_test(NAME QnD.NativeVscCatalogParity COMMAND QndNativeVscIntegrationTests --catalog)
  add_test(NAME QnD.NativeVscDrums COMMAND QndNativeVscIntegrationTests --drums)
  add_test(NAME QnD.VscCc1Product COMMAND QndNativeVscIntegrationTests --cc1)
  add_test(NAME QnD.VscCc1VST3 COMMAND QndNativeVscIntegrationTests --cc1-vst3
    "${CMAKE_CURRENT_BINARY_DIR}/ROMneziaDesignerQnD_artefacts/$<CONFIG>/VST3/ROMneziaDesignerQnD.vst3")
  set_tests_properties(QnD.VscCc1Product QnD.VscCc1VST3 PROPERTIES TIMEOUT 180)
  add_test(NAME QnD.ScvaCc1Product COMMAND QndNativeVscIntegrationTests --scva-cc1)
  add_test(NAME QnD.ScvaCc1VST3 COMMAND QndNativeVscIntegrationTests --scva-cc1-vst3
    "${CMAKE_CURRENT_BINARY_DIR}/ROMneziaDesignerQnD_artefacts/$<CONFIG>/VST3/ROMneziaDesignerQnD.vst3")
  set_tests_properties(QnD.ScvaCc1Product QnD.ScvaCc1VST3 PROPERTIES TIMEOUT 180)
  add_executable(QndVscCc1Tests tests/VscCc1Tests.cpp)
  target_compile_definitions(QndVscCc1Tests PRIVATE
    QND_DEFAULT_MEDIA_DIR="${QND_OWNER_MEDIA}" QND_OWNER_VSC_MODULE="${QND_OWNER_VSC_MODULE}")
  target_link_libraries(QndVscCc1Tests PRIVATE qnd_native_vsc32)
  add_test(NAME QnD.VscCc1 COMMAND QndVscCc1Tests)
  set_tests_properties(QnD.VscCc1 PROPERTIES TIMEOUT 180)
  add_executable(QndVscControlFunctionTests tests/VscControlFunctionTests.cpp)
  target_include_directories(QndVscControlFunctionTests PRIVATE src)
  target_compile_definitions(QndVscControlFunctionTests PRIVATE
    QND_DEFAULT_MEDIA_DIR="${QND_OWNER_MEDIA}" QND_OWNER_VSC_MODULE="${QND_OWNER_VSC_MODULE}")
  target_link_libraries(QndVscControlFunctionTests PRIVATE qnd_native_vsc32)
  add_test(NAME QnD.VscControlFunctions COMMAND QndVscControlFunctionTests)
  set_tests_properties(QnD.VscControlFunctions PROPERTIES TIMEOUT 600)
  juce_add_console_app(QndScvaControlFunctionTests PRODUCT_NAME "QnD SCVA control function checks")
  target_sources(QndScvaControlFunctionTests PRIVATE tests/ScvaControlFunctionTests.cpp)
  target_compile_definitions(QndScvaControlFunctionTests PRIVATE
    QND_SCVA_PRODUCT_COORDINATES_FILE="${CMAKE_CURRENT_SOURCE_DIR}/../../90_Outputs/02_Designer_QnD/preparation-scva-controls-v0.4.26/product-coordinates.csv")
  target_link_libraries(QndScvaControlFunctionTests PRIVATE ROMneziaDesignerQnD)
  get_filename_component(QND_SCVA_CONTROL_EVIDENCE_ROOT
    "${CMAKE_CURRENT_BINARY_DIR}/../preparation-scva-controls-v0.4.26" ABSOLUTE)
  add_test(NAME QnD.ScvaControlFunctions COMMAND QndScvaControlFunctionTests --verify
    "${QND_SCVA_CONTROL_EVIDENCE_ROOT}")
  set_tests_properties(QnD.ScvaControlFunctions PROPERTIES TIMEOUT 1800)
  add_test(NAME QnD.ProductVersion.Policy
    COMMAND "${CMAKE_COMMAND}" -DROMNEZIA_ROOT=${CMAKE_CURRENT_SOURCE_DIR}
      -DROMNEZIA_VERSION_TEST_OUTPUT=${CMAKE_CURRENT_BINARY_DIR}/product-version-policy
      -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tests/ProductVersionPolicyTests.cmake")
  juce_add_console_app(QndPatchControlsTests PRODUCT_NAME "QnD envelope control checks")
  target_sources(QndPatchControlsTests PRIVATE tests/PatchControlsTests.cpp)
  target_compile_definitions(QndPatchControlsTests PRIVATE QND_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
  target_link_libraries(QndPatchControlsTests PRIVATE ROMneziaDesignerQnD)
  add_test(NAME QnD.PatchControls COMMAND QndPatchControlsTests)
  add_test(NAME QnD.ControlProfiles COMMAND QndPatchControlsTests --profiles)
  juce_add_console_app(QndPatchBrowserTests PRODUCT_NAME "QnD browser presentation checks")
  target_sources(QndPatchBrowserTests PRIVATE tests/PatchBrowserTests.cpp)
  target_link_libraries(QndPatchBrowserTests PRIVATE ROMneziaDesignerQnD)
  add_test(NAME QnD.PatchBrowser COMMAND QndPatchBrowserTests)
  juce_add_console_app(QndBrowserUiTests PRODUCT_NAME "QnD browser UI checks")
  target_sources(QndBrowserUiTests PRIVATE tests/BrowserUiTests.cpp)
  target_link_libraries(QndBrowserUiTests PRIVATE ROMneziaDesignerQnD)
  add_test(NAME QnD.BrowserUI COMMAND QndBrowserUiTests)
  juce_add_console_app(QndFactoryStartupTests PRODUCT_NAME "QnD factory startup and compatibility checks")
  target_sources(QndFactoryStartupTests PRIVATE tests/FactoryStartupTests.cpp)
  target_compile_definitions(QndFactoryStartupTests PRIVATE JUCE_PLUGINHOST_VST3=1
    QND_TEST_PROGRAM_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/programs")
  target_link_libraries(QndFactoryStartupTests PRIVATE ROMneziaDesignerQnD QndProgramBankResources)
  add_test(NAME QnD.FactoryStartup COMMAND QndFactoryStartupTests)
  add_test(NAME QnD.ProgramEnvelope COMMAND QndFactoryStartupTests --program-envelope)
  if(QND_EMBED_OWNER_MEDIA_DEFAULTS)
    add_test(NAME QnD.FactoryBank COMMAND QndFactoryStartupTests --factory-bank)
  endif()
  juce_add_console_app(QndGm98PitchTests PRODUCT_NAME "QnD GM98 pitch checks")
  target_sources(QndGm98PitchTests PRIVATE tests/Gm98PitchTests.cpp)
  target_link_libraries(QndGm98PitchTests PRIVATE ROMneziaDesignerQnD)
  add_test(NAME QnD.Gm98Pitch COMMAND QndGm98PitchTests)
  juce_add_console_app(QndGm98VolumeTests PRODUCT_NAME "QnD GM98 volume timing checks")
  target_sources(QndGm98VolumeTests PRIVATE tests/Gm98VolumeTests.cpp)
  # Include the local generated adapter in this test TU for synthetic-bank
  # fixtures; no test hooks or mutable research inputs enter the plugin.
  target_compile_definitions(QndGm98VolumeTests PRIVATE QND_GM98_TEST_SOURCE="${QND_GM98_SOURCE}")
  target_link_libraries(QndGm98VolumeTests PRIVATE ROMneziaDesignerQnD)
  add_test(NAME QnD.Gm98Volume COMMAND QndGm98VolumeTests)
  add_test(NAME QnD.CalibrationMerge COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/CalibrationMergeTests.py")
  add_executable(QndVelocityCurveTests tests/VelocityCurveTests.cpp)
  target_include_directories(QndVelocityCurveTests PRIVATE src)
  add_test(NAME QnD.VelocityCurve COMMAND QndVelocityCurveTests)
  juce_add_console_app(QndNoteLifecycleTests PRODUCT_NAME "QnD note lifecycle checks")
  target_sources(QndNoteLifecycleTests PRIVATE tests/NoteLifecycleTests.cpp)
  target_link_libraries(QndNoteLifecycleTests PRIVATE ROMneziaDesignerQnD)
  add_test(NAME QnD.NoteLifecycle COMMAND QndNoteLifecycleTests)
  add_executable(QndFidelityAudit tests/FidelityAudit.cpp)
  target_link_libraries(QndFidelityAudit PRIVATE ROMneziaDesignerQnD)
  add_executable(QndRegisterAudit tests/RegisterAudit.cpp)
  target_link_libraries(QndRegisterAudit PRIVATE ROMneziaDesignerQnD)
  add_executable(QndVscMappingTests tests/VscMappingTests.cpp tests/ScvaCandidateTables.cpp)
  target_link_libraries(QndVscMappingTests PRIVATE ROMneziaDesignerQnD)
  add_test(NAME QnD.VscMapping COMMAND QndVscMappingTests)
  juce_add_console_app(QndAudioTests PRODUCT_NAME "QnD audio safety checks")
  target_sources(QndAudioTests PRIVATE tests/AudioSafetyTests.cpp)
  target_link_libraries(QndAudioTests PRIVATE ROMneziaDesignerQnD)
  add_test(NAME QnD.AudioSafety COMMAND QndAudioTests)
  juce_add_console_app(QndSmokeTests PRODUCT_NAME "QnD integration checks")
  target_sources(QndSmokeTests PRIVATE tests/SmokeTests.cpp)
  target_compile_definitions(QndSmokeTests PRIVATE JUCE_PLUGINHOST_VST3=1
    QND_PROGRAM_DIR="${CMAKE_CURRENT_SOURCE_DIR}/programs")
  target_link_libraries(QndSmokeTests PRIVATE ROMneziaDesignerQnD)
  add_test(NAME QnD.Instrument COMMAND QndSmokeTests)
  add_test(NAME QnD.EnvelopeUI COMMAND QndSmokeTests --envelope-ui)
  add_test(NAME QnD.PerformanceUI COMMAND QndSmokeTests --performance-ui)
  add_test(NAME QnD.Percussion COMMAND QndSmokeTests --percussion-check)
  juce_add_console_app(QndScvaDrumTests PRODUCT_NAME "QnD SCVA factory drum checks")
  target_sources(QndScvaDrumTests PRIVATE tests/ScvaDrumTests.cpp)
  target_compile_definitions(QndScvaDrumTests PRIVATE QND_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
  target_link_libraries(QndScvaDrumTests PRIVATE ROMneziaDesignerQnD)
  add_test(NAME QnD.ScvaDrums COMMAND QndScvaDrumTests)
  juce_add_console_app(QndScvaMelodicTvaCandidateTests PRODUCT_NAME "QnD SCVA melodic TVA candidate checks")
  target_sources(QndScvaMelodicTvaCandidateTests PRIVATE
    tests/ScvaMelodicTvaCandidateTests.cpp tests/ScvaCandidateTables.cpp)
  target_include_directories(QndScvaMelodicTvaCandidateTests PRIVATE src)
  target_link_libraries(QndScvaMelodicTvaCandidateTests PRIVATE
    ROMneziaDesignerQnD juce::juce_cryptography)
  add_test(NAME QnD.ScvaMelodicTvaCandidate COMMAND QndScvaMelodicTvaCandidateTests)
  option(QND_RUN_PARKED_RESEARCH_TESTS "Run unadmitted SCVA research contracts as well as product gates" OFF)
  set(QND_SCVA_REFERENCE_IMAGE
    "${QND_OWNER_ASSETS}/Sound-Canvas-VA/v1.1.6-reference/SCCore.dll")
  if(QND_ENABLE_SCVA_PITCH_LFO_CANDIDATE AND
     NOT EXISTS "${QND_SCVA_REFERENCE_IMAGE}")
    message(FATAL_ERROR
      "SCVA pitch-LFO candidate qualification requires the pinned owner SCCore.dll; "
      "set QND_OWNER_ASSETS or disable QND_ENABLE_SCVA_PITCH_LFO_CANDIDATE.")
  endif()
  if(EXISTS "${QND_SCVA_REFERENCE_IMAGE}")
    add_test(NAME QnD.ScvaMelodicTvaJp8ClavSourceReference
      COMMAND QndScvaMelodicTvaCandidateTests
        --jp8-clav-source-reference "${QND_SCVA_REFERENCE_IMAGE}")
  endif()
  juce_add_console_app(QndScvaPitchLfoCandidateTests PRODUCT_NAME "QnD SCVA deterministic pitch LFO candidate checks")
  target_sources(QndScvaPitchLfoCandidateTests PRIVATE tests/ScvaPitchLfoCandidateTests.cpp)
  target_include_directories(QndScvaPitchLfoCandidateTests PRIVATE src)
  target_link_libraries(QndScvaPitchLfoCandidateTests PRIVATE ROMneziaDesignerQnD)
  add_test(NAME QnD.ScvaPitchLfoCandidate COMMAND QndScvaPitchLfoCandidateTests)
  juce_add_console_app(QndScvaCc1Tests PRODUCT_NAME "QnD SCVA CC1 pitch modulation checks")
  target_sources(QndScvaCc1Tests PRIVATE tests/ScvaCc1Tests.cpp)
  target_include_directories(QndScvaCc1Tests PRIVATE src)
  target_link_libraries(QndScvaCc1Tests PRIVATE ROMneziaDesignerQnD)
  add_test(NAME QnD.ScvaCc1 COMMAND QndScvaCc1Tests)
  add_test(NAME QnD.ScvaCc1Preparation
    COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_scva_cc1_runtime_preparation.py")
  if(EXISTS "${QND_SCVA_REFERENCE_IMAGE}")
    foreach(event_age IN ITEMS 1152 1280 1408 1439 1440)
      add_test(NAME QnD.ScvaCc1HeldControlTick${event_age}
        COMMAND QndScvaCc1Tests --verify-held-event-control-tick ${event_age}
          "${CMAKE_CURRENT_BINARY_DIR}/scva-cc1-held-control-tick-${event_age}")
      set_tests_properties(QnD.ScvaCc1HeldControlTick${event_age}
        PROPERTIES TIMEOUT 30)
    endforeach()
    add_test(NAME QnD.ScvaCc1RenderedOracle
      COMMAND QndScvaCc1Tests --rendered-oracle)
    add_test(NAME QnD.ScvaCc1UpperRootOracle
      COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_scva_cc1_upper_root_oracle.py"
        --executable "$<TARGET_FILE:QndScvaCc1Tests>"
        --work-dir "${CMAKE_CURRENT_BINARY_DIR}")
    add_test(NAME QnD.ScvaCc1VelocityOracle
      COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_scva_cc1_velocity_oracle.py"
        --executable "$<TARGET_FILE:QndScvaCc1Tests>"
        --work-dir "${CMAKE_CURRENT_BINARY_DIR}")
    add_test(NAME QnD.ScvaCc1CrossPatchOracle
      COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_scva_cc1_cross_patch_oracle.py"
        --executable "$<TARGET_FILE:QndScvaCc1Tests>"
        --work-dir "${CMAKE_CURRENT_BINARY_DIR}")
    add_test(NAME QnD.ScvaCc1MutedVelocityOracle
      COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_scva_cc1_muted_velocity_oracle.py"
        --executable "$<TARGET_FILE:QndScvaCc1Tests>"
        --work-dir "${CMAKE_CURRENT_BINARY_DIR}")
    add_test(NAME QnD.ScvaCc1MutedRoot73Oracle
      COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_scva_cc1_muted_root73_oracle.py"
        --executable "$<TARGET_FILE:QndScvaCc1Tests>"
        --work-dir "${CMAKE_CURRENT_BINARY_DIR}")
    add_test(NAME QnD.ScvaCc1MutedRoots64And67Oracle
      COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_scva_cc1_muted_roots64_67_oracle.py"
        --executable "$<TARGET_FILE:QndScvaCc1Tests>"
        --work-dir "${CMAKE_CURRENT_BINARY_DIR}")
    add_test(NAME QnD.ScvaCc1MutedRoots58To84Oracle
      COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_scva_cc1_muted_roots58_84_oracle.py"
        --executable "$<TARGET_FILE:QndScvaCc1Tests>"
        --work-dir "${CMAKE_CURRENT_BINARY_DIR}")
    add_test(NAME QnD.ScvaCc1MutedRoot91ZoneOracle
      COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_scva_cc1_muted_root91_zone_oracle.py"
        --executable "$<TARGET_FILE:QndScvaCc1Tests>"
        --work-dir "${CMAKE_CURRENT_BINARY_DIR}")
    add_test(NAME QnD.ScvaCc1MutedRoot87UpperZoneOracle
      COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_scva_cc1_muted_root87_upper_zone_oracle.py"
        --executable "$<TARGET_FILE:QndScvaCc1Tests>"
        --work-dir "${CMAKE_CURRENT_BINARY_DIR}")
    add_test(NAME QnD.ScvaCc1ChurchOrganOracle
      COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_scva_cc1_church_organ_oracle.py"
        --executable "$<TARGET_FILE:QndScvaCc1Tests>"
        --work-dir "${CMAKE_CURRENT_BINARY_DIR}")
    add_test(NAME QnD.ScvaCc1HarpsichordRootOracle
      COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_scva_cc1_harpsichord_root_oracle.py"
        --executable "$<TARGET_FILE:QndScvaCc1Tests>"
        --work-dir "${CMAKE_CURRENT_BINARY_DIR}")
    add_test(NAME QnD.ScvaCc1HarpsichordVelocityOracle
      COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_scva_cc1_harpsichord_velocity_oracle.py"
        --executable "$<TARGET_FILE:QndScvaCc1Tests>"
        --work-dir "${CMAKE_CURRENT_BINARY_DIR}"
        --root-key 49)
    add_test(NAME QnD.ScvaCc1HarpsichordRoot101VelocityOracle
      COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_scva_cc1_harpsichord_velocity_oracle.py"
        --executable "$<TARGET_FILE:QndScvaCc1Tests>"
        --work-dir "${CMAKE_CURRENT_BINARY_DIR}"
        --root-key 101)
    add_test(NAME QnD.ScvaCc1HarpsichordRoot108VelocityOracle
      COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_scva_cc1_harpsichord_velocity_oracle.py"
        --executable "$<TARGET_FILE:QndScvaCc1Tests>"
        --work-dir "${CMAKE_CURRENT_BINARY_DIR}"
        --root-key 108)
    add_test(NAME QnD.ScvaCc1LowKeyHilbertOracle
      COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_scva_cc1_low_key_hilbert_oracle.py"
        --executable "$<TARGET_FILE:QndScvaCc1Tests>"
        --work-dir "${CMAKE_CURRENT_BINARY_DIR}")
    add_test(NAME QnD.ScvaCc1PolyphonicOracle
      COMMAND QndScvaCc1Tests --polyphonic-oracle)
    add_test(NAME QnD.ScvaCc1AcousticDelayedPolyphonyOracle
      COMMAND QndScvaCc1Tests --acoustic-delayed-polyphony-oracle)
    add_test(NAME QnD.ScvaCc1RetriggerOracle
      COMMAND QndScvaCc1Tests --retrigger-oracle)
    add_test(NAME QnD.ScvaCc1VoiceStealOracle
      COMMAND QndScvaCc1Tests --voice-steal-oracle)
    add_test(NAME QnD.ScvaCc1ReceiveGateOracle
      COMMAND QndScvaCc1Tests --receive-gate-oracle)
    add_test(NAME QnD.ScvaCc1PitchBendOracle
      COMMAND QndScvaCc1Tests --pitch-bend-oracle)
    add_test(NAME QnD.ScvaCc1ReceiveGateTransitionOracle
      COMMAND QndScvaCc1Tests --receive-gate-transition-oracle)
  endif()
  if(QND_ENABLE_SCVA_PITCH_LFO_CANDIDATE AND
     EXISTS "${QND_SCVA_REFERENCE_IMAGE}")
    target_compile_definitions(QndScvaCc1Tests PRIVATE
      QND_SCVA_CC1_FACTORY_LFO_TEST=1)
    add_test(NAME QnD.ScvaCc1FactoryComposition
      COMMAND QndScvaCc1Tests --factory-composition)
  endif()
  if(EXISTS "${QND_SCVA_REFERENCE_IMAGE}")
    add_test(NAME QnD.ScvaPitchLfoMutedTrumpetSourceReference
      COMMAND QndScvaPitchLfoCandidateTests
        --muted-trumpet-source-reference "${QND_SCVA_REFERENCE_IMAGE}")
  endif()
  add_test(NAME QnD.ScvaNativeTvfCandidate COMMAND QndVscMappingTests --parked-tvf-contracts)
  set(QND_PARKED_RESEARCH_TESTS QnD.ScvaMelodicTvaCandidate QnD.ScvaPitchLfoCandidate QnD.ScvaNativeTvfCandidate)
  if(EXISTS "${QND_SCVA_REFERENCE_IMAGE}")
    list(APPEND QND_PARKED_RESEARCH_TESTS QnD.ScvaMelodicTvaJp8ClavSourceReference QnD.ScvaPitchLfoMutedTrumpetSourceReference)
  endif()
  set_tests_properties(${QND_PARKED_RESEARCH_TESTS} PROPERTIES LABELS "parked-research")
  if(NOT QND_RUN_PARKED_RESEARCH_TESTS)
    set_tests_properties(${QND_PARKED_RESEARCH_TESTS} PROPERTIES DISABLED TRUE)
  endif()
  add_executable(QndScvaTailAudit tests/ScvaTailAudit.cpp)
  target_link_libraries(QndScvaTailAudit PRIVATE ROMneziaDesignerQnD)
  add_test(NAME QnD.VST3Artifact COMMAND QndSmokeTests --vst3-check
    "${CMAKE_CURRENT_BINARY_DIR}/ROMneziaDesignerQnD_artefacts/$<CONFIG>/VST3/ROMneziaDesignerQnD.vst3")
  add_test(NAME QnD.CatalogAudio COMMAND QndSmokeTests --catalog-audit)
  add_test(NAME QnD.CheckpointTails COMMAND QndSmokeTests --checkpoint-audit "${CMAKE_CURRENT_BINARY_DIR}/checkpoint-audit")
  get_filename_component(QND_OUTPUT_PARENT "${CMAKE_CURRENT_BINARY_DIR}" DIRECTORY)
  set(QND_METER_BASELINE "${QND_OUTPUT_PARENT}/build-v0.4.12/ROMneziaDesignerQnD_artefacts/Release/VST3/ROMneziaDesignerQnD.vst3")
  if(EXISTS "${QND_METER_BASELINE}")
    add_test(NAME QnD.UnchangedMeterAudioParity COMMAND QndSmokeTests --meter-unaffected-parity "${QND_METER_BASELINE}"
      "${CMAKE_CURRENT_BINARY_DIR}/ROMneziaDesignerQnD_artefacts/$<CONFIG>/VST3/ROMneziaDesignerQnD.vst3")
  endif()
  set(QND_MEMORY_BASELINE "${QND_OUTPUT_PARENT}/build-v0.4.13/ROMneziaDesignerQnD_artefacts/Release/VST3/ROMneziaDesignerQnD.vst3")
  if(EXISTS "${QND_MEMORY_BASELINE}")
    add_test(NAME QnD.UnchangedMemoryVST3Parity COMMAND QndMemoryPlaybackTests --vst3-unaffected-parity "${QND_MEMORY_BASELINE}"
      "${CMAKE_CURRENT_BINARY_DIR}/ROMneziaDesignerQnD_artefacts/$<CONFIG>/VST3/ROMneziaDesignerQnD.vst3")
  endif()
  set(QND_POLARITY_BASELINE "${QND_OUTPUT_PARENT}/build-v0.4.14/ROMneziaDesignerQnD_artefacts/Release/VST3/ROMneziaDesignerQnD.vst3")
  if(EXISTS "${QND_POLARITY_BASELINE}")
    add_test(NAME QnD.UnchangedNormalPolarityParity COMMAND QndMemoryPlaybackTests --vst3-unaffected-parity "${QND_POLARITY_BASELINE}"
      "${CMAKE_CURRENT_BINARY_DIR}/ROMneziaDesignerQnD_artefacts/$<CONFIG>/VST3/ROMneziaDesignerQnD.vst3" "0.4.14")
  endif()
  set(QND_PREVIOUS_CHECKPOINT "${QND_OUTPUT_PARENT}/build-v0.4.16/ROMneziaDesignerQnD_artefacts/Release/VST3/ROMneziaDesignerQnD.vst3")
  if(EXISTS "${QND_PREVIOUS_CHECKPOINT}")
    add_test(NAME QnD.UnchangedV0416Parity COMMAND QndMemoryPlaybackTests --vst3-unaffected-parity "${QND_PREVIOUS_CHECKPOINT}"
      "${CMAKE_CURRENT_BINARY_DIR}/ROMneziaDesignerQnD_artefacts/$<CONFIG>/VST3/ROMneziaDesignerQnD.vst3" "0.4.16")
  endif()
  set(QND_V0424_BASELINE "${QND_OUTPUT_PARENT}/build-v0.4.24/ROMneziaDesignerQnD_artefacts/Release/VST3/ROMneziaDesignerQnD.vst3")
  if(EXISTS "${QND_V0424_BASELINE}")
    add_test(NAME QnD.BrowserAliasVST3Compatibility COMMAND QndFactoryStartupTests --vst3 "${QND_V0424_BASELINE}"
      "${CMAKE_CURRENT_BINARY_DIR}/ROMneziaDesignerQnD_artefacts/$<CONFIG>/VST3/ROMneziaDesignerQnD.vst3")
  endif()
  set(QND_V0425_BASELINE "${QND_OUTPUT_PARENT}/build-v0.4.25/ROMneziaDesignerQnD_artefacts/Release/VST3/ROMneziaDesignerQnD.vst3")
  if(EXISTS "${QND_V0425_BASELINE}")
    add_test(NAME QnD.UnchangedV0425OriginalParity COMMAND QndMemoryPlaybackTests --vst3-parity "${QND_V0425_BASELINE}"
      "${CMAKE_CURRENT_BINARY_DIR}/ROMneziaDesignerQnD_artefacts/$<CONFIG>/VST3/ROMneziaDesignerQnD.vst3" "0.4.25")
  endif()
  set(QND_MAP_IDENTITY_AUDIT_ROOT "" CACHE PATH "Retained local map-identity audit for browser admission verification")
  if(EXISTS "${QND_MAP_IDENTITY_AUDIT_ROOT}/manifest.json")
    add_test(NAME QnD.BrowserEvidence COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/Prepare-PatchBrowserAliases.py"
      --check --audit-root "${QND_MAP_IDENTITY_AUDIT_ROOT}" --media-root "${QND_OWNER_MEDIA}"
      --catalog "${QND_OUTPUT_PARENT}/build-v0.4.24/qnd-catalog-audit.csv"
      --profiles "${CMAKE_CURRENT_BINARY_DIR}/qnd-control-profiles.json"
      --verification "${CMAKE_CURRENT_SOURCE_DIR}/docs/envelope-controls/scva-control-qualification-v0.4.26.json"
      --source-admission "${CMAKE_CURRENT_SOURCE_DIR}/docs/v0.4.32-browser-source-admission.json"
      --ledger "${CMAKE_CURRENT_SOURCE_DIR}/docs/browser-v0.4.32-alias-ledger.csv")
    set_tests_properties(QnD.BrowserEvidence PROPERTIES DEPENDS QnD.ControlProfiles TIMEOUT 120)
  endif()
  set(QND_V0426_BASELINE "${QND_OUTPUT_PARENT}/build-v0.4.26/ROMneziaDesignerQnD_artefacts/Release/VST3/ROMneziaDesignerQnD.vst3")
  if(EXISTS "${QND_V0426_BASELINE}")
    add_test(NAME QnD.UnchangedV0426Parity COMMAND QndMemoryPlaybackTests --vst3-parity "${QND_V0426_BASELINE}"
      "${CMAKE_CURRENT_BINARY_DIR}/ROMneziaDesignerQnD_artefacts/$<CONFIG>/VST3/ROMneziaDesignerQnD.vst3" "0.4.26")
    add_test(NAME QnD.LegacyMixedVST3Parity COMMAND QndMemoryPlaybackTests --vst3-mixed-parity "${QND_V0426_BASELINE}"
      "${CMAKE_CURRENT_BINARY_DIR}/ROMneziaDesignerQnD_artefacts/$<CONFIG>/VST3/ROMneziaDesignerQnD.vst3" "0.4.26")
  endif()
  add_test(NAME QnD.MixedVST3Restoration COMMAND QndMemoryPlaybackTests --vst3-mixed-parity
    "${CMAKE_CURRENT_BINARY_DIR}/ROMneziaDesignerQnD_artefacts/$<CONFIG>/VST3/ROMneziaDesignerQnD.vst3"
    "${CMAKE_CURRENT_BINARY_DIR}/ROMneziaDesignerQnD_artefacts/$<CONFIG>/VST3/ROMneziaDesignerQnD.vst3" "${ROMNEZIA_PRODUCT_VERSION}")
  add_test(NAME QnD.CheckpointVST3Restoration COMMAND QndMemoryPlaybackTests --vst3-parity
    "${CMAKE_CURRENT_BINARY_DIR}/ROMneziaDesignerQnD_artefacts/$<CONFIG>/VST3/ROMneziaDesignerQnD.vst3"
    "${CMAKE_CURRENT_BINARY_DIR}/ROMneziaDesignerQnD_artefacts/$<CONFIG>/VST3/ROMneziaDesignerQnD.vst3" "${ROMNEZIA_PRODUCT_VERSION}")
endif()
# Deliberately no install/package/publish target in this local project.

  juce_add_console_app(QndGm98VolumeTests PRODUCT_NAME "QnD GM98 volume timing checks")
  target_sources(QndGm98VolumeTests PRIVATE tests/Gm98VolumeTests.cpp)
  # Include the local generated adapter in this test TU for synthetic-bank
  # fixtures; no test hooks or mutable research inputs enter the plugin.
  target_compile_definitions(QndGm98VolumeTests PRIVATE QND_GM98_TEST_SOURCE="${QND_GM98_SOURCE}")
  target_link_libraries(QndGm98VolumeTests PRIVATE ROMneziaDesignerQnD)
