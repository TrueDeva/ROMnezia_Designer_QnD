add_library(romnezia_adel_gm98 STATIC
  src/gm98_backend.cpp)
add_library(gehenna::adel_gm98 ALIAS romnezia_adel_gm98)

target_include_directories(romnezia_adel_gm98 PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(romnezia_adel_gm98 PUBLIC gehenna::adel)

if(BUILD_TESTING)
  add_executable(romnezia_gm98_backend_tests tests/gm98_backend_tests.cpp)
  target_link_libraries(romnezia_gm98_backend_tests PRIVATE gehenna::adel_gm98)
  target_compile_definitions(romnezia_gm98_backend_tests PRIVATE
    ROMNEZIA_GM98_CATALOG_PATH="${CMAKE_SOURCE_DIR}/research/profiles/microsoft-gm98/gm98-win98se-patches.csv")
  add_test(NAME ROMnezia.ADEL.GM98Backend COMMAND romnezia_gm98_backend_tests)
endif()
