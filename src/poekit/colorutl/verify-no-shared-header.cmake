# Checks that a legacy POE keeps its rexlib_header to itself: the loader
# finds a module through poco_rexlib_get, and two copies of one module
# loaded at once (a script's and a copy beside another script) must not
# both define the same global.
#
#   cmake -DNM=<nm> -DMODULE=<file.poe> -P verify-no-shared-header.cmake

foreach(_var NM MODULE)
    if(NOT ${_var})
        message(FATAL_ERROR "verify-no-shared-header: ${_var} is required")
    endif()
endforeach()

execute_process(
    COMMAND "${NM}" -g "${MODULE}"
    RESULT_VARIABLE _rc
    OUTPUT_VARIABLE _out
    ERROR_VARIABLE _err
)
if(NOT _rc EQUAL 0)
    message(FATAL_ERROR "verify-no-shared-header: ${NM} failed (${_rc}): ${_err}")
endif()
if(NOT _out MATCHES "[ \t]_?poco_rexlib_get\n")
    message(FATAL_ERROR "verify-no-shared-header: ${MODULE} does not export poco_rexlib_get")
endif()
if(_out MATCHES "[ \t][A-Z] _?rexlib_header\n")
    message(FATAL_ERROR "verify-no-shared-header: ${MODULE} exports rexlib_header")
endif()
message(STATUS "verify-no-shared-header: ${MODULE} keeps rexlib_header to itself")
