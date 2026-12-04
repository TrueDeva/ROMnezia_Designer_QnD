# Check exact owner-media identity before executing the numerical regression.
foreach(_input IN ITEMS
    "control.rom|effc6132d68f7e300aaef915ccdd08aba93606c22d23e580daf9ea6617913af1"
    "cpu.rom|7e1bacd1d7c62ed66e465ba05597dcd60dfc13fc23de0287fdbce6cf906c6544")
  string(REPLACE "|" ";" _parts "${_input}")
  list(GET _parts 0 _name)
  list(GET _parts 1 _expected)
  if(NOT EXISTS "${QND_SC55_ROOT}/${_name}")
    message(FATAL_ERROR "SC-55 native regression requires the exact external ${_name}")
  endif()
  file(SHA256 "${QND_SC55_ROOT}/${_name}" _actual)
  if(NOT _actual STREQUAL _expected)
    message(FATAL_ERROR "SC-55 native regression media identity mismatch: ${_name}")
  endif()
endforeach()
execute_process(COMMAND "${QND_SC55_TEST}" "${QND_SC55_ROOT}" RESULT_VARIABLE _result)
if(NOT _result EQUAL 0)
  message(FATAL_ERROR "SC-55 bounded native findings regression failed: ${_result}")
endif()
