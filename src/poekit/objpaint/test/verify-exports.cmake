# Checks that a descriptor-ABI module exports only its entry point.
#
#   cmake -DNM=<nm> -DMODULE=<file.poe> -DPLATFORM=<apple|elf>
#         -P verify-exports.cmake
#
# The module links Animator's static gfxlib and raster; their pj_* symbols
# must stay inside it.  On Windows a DLL exports only what is marked
# __declspec(dllexport), which is poco_module_get alone, so no check runs
# there.

foreach(_var NM MODULE PLATFORM)
    if(NOT ${_var})
        message(FATAL_ERROR "verify-exports: ${_var} is required")
    endif()
endforeach()

if(PLATFORM STREQUAL "apple")
    set(_args -g -U "${MODULE}")
    set(_entry "_poco_module_get")
else()
    set(_args -D -g --defined-only "${MODULE}")
    set(_entry "poco_module_get")
endif()

execute_process(
    COMMAND "${NM}" ${_args}
    RESULT_VARIABLE _rc
    OUTPUT_VARIABLE _out
    ERROR_VARIABLE _err
)
if(NOT _rc EQUAL 0)
    message(FATAL_ERROR "verify-exports: ${NM} failed (${_rc}): ${_err}")
endif()

string(REPLACE "\n" ";" _lines "${_out}")
set(_found FALSE)
set(_extra "")
foreach(_line IN LISTS _lines)
    string(STRIP "${_line}" _line)
    if(_line STREQUAL "")
        continue()
    endif()
    # "<address> <type> <name>"
    string(REGEX REPLACE "^.* ([^ ]+)$" "\\1" _name "${_line}")
    string(REGEX REPLACE "^.* ([A-Za-z]) [^ ]+$" "\\1" _type "${_line}")
    if(_name STREQUAL _entry)
        set(_found TRUE)
    elseif(_type STREQUAL "A" OR _name MATCHES "^(_init|_fini)$")
        # ELF linker-defined markers (_edata, _end, __bss_start) and the
        # init/fini sections are not the module's API.
    else()
        list(APPEND _extra "${_line}")
    endif()
endforeach()

if(NOT _found)
    message(FATAL_ERROR "verify-exports: ${MODULE} does not export ${_entry}")
endif()
if(_extra)
    list(JOIN _extra "\n  " _extra_text)
    message(FATAL_ERROR
        "verify-exports: ${MODULE} exports more than ${_entry}:\n  ${_extra_text}")
endif()
message(STATUS "verify-exports: ${MODULE} exports only ${_entry}")
