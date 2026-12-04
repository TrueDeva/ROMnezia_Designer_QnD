cmake_minimum_required(VERSION 3.25)
project(ROMneziaMu10Experimental LANGUAGES C CXX)
include(CTest)
option(MU10_EXPERIMENTAL_BUILD_TESTING "Build MU-10 experimental tests" ON)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT TARGET romnezia::project_options)
  add_library(romnezia_mu10_experimental_project_options INTERFACE)
  add_library(romnezia::project_options ALIAS romnezia_mu10_experimental_project_options)
endif()
if(NOT TARGET gehenna::adel)
  set(BUILD_TESTING OFF)
  add_subdirectory("${CMAKE_CURRENT_LIST_DIR}/../../../adel" adel)
endif()

add_library(romnezia_mu10_experimental STATIC
  src/mu10_experimental_dpcm.c
  src/mu10_experimental_envelope.c
  src/mu10_experimental_filter.c
  src/mu10_experimental_lfo.c
  src/mu10_experimental_pan.c
  src/mu10_experimental_pitch.c
  ../src/word_conversion.c
  src/mu10_experimental_backend.cpp)
target_include_directories(romnezia_mu10_experimental PUBLIC include ../include)
set_target_properties(romnezia_mu10_experimental PROPERTIES
  C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF
  CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF
  POSITION_INDEPENDENT_CODE ON)
target_link_libraries(romnezia_mu10_experimental PUBLIC gehenna::adel)
if(MSVC)
  target_compile_options(romnezia_mu10_experimental PRIVATE /W4 /WX)
else()
  target_compile_options(romnezia_mu10_experimental PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()

if(MU10_EXPERIMENTAL_BUILD_TESTING)
  add_executable(romnezia_mu10_experimental_dpcm_tests tests/dpcm_contract.c)
  target_link_libraries(romnezia_mu10_experimental_dpcm_tests PRIVATE romnezia_mu10_experimental)
  set_target_properties(romnezia_mu10_experimental_dpcm_tests PROPERTIES
    C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
  if(MSVC)
    target_compile_options(romnezia_mu10_experimental_dpcm_tests PRIVATE /W4 /WX)
  else()
    target_compile_options(romnezia_mu10_experimental_dpcm_tests PRIVATE -Wall -Wextra -Wpedantic -Werror)
  endif()
  add_test(NAME MU10.Experimental.DPCM COMMAND romnezia_mu10_experimental_dpcm_tests)

  add_executable(romnezia_mu10_experimental_engine_tests tests/engine_contract.cpp)
  target_link_libraries(romnezia_mu10_experimental_engine_tests PRIVATE
    romnezia_mu10_experimental)
  set_target_properties(romnezia_mu10_experimental_engine_tests PROPERTIES
    CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
  if(MSVC)
    target_compile_options(romnezia_mu10_experimental_engine_tests PRIVATE /W4 /WX)
  else()
    target_compile_options(romnezia_mu10_experimental_engine_tests PRIVATE
      -Wall -Wextra -Wpedantic -Werror)
  endif()
  add_test(NAME MU10.Experimental.Engine COMMAND romnezia_mu10_experimental_engine_tests)

  add_executable(romnezia_mu10_experimental_render_probe tests/render_probe.cpp)
  target_link_libraries(romnezia_mu10_experimental_render_probe PRIVATE
    romnezia_mu10_experimental)
  set_target_properties(romnezia_mu10_experimental_render_probe PROPERTIES
    CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
  if(MSVC)
    target_compile_options(romnezia_mu10_experimental_render_probe PRIVATE /W4 /WX)
  else()
    target_compile_options(romnezia_mu10_experimental_render_probe PRIVATE
      -Wall -Wextra -Wpedantic -Werror)
  endif()
endif()
