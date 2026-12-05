# The preprocessor reads CRLF sources as C does: a CRLF ends a line, so a
# backslash before it continues the line, and a comment inside a continued
# #define is still a comment.  The fixture is written here with CRLF endings
# so that no checkout setting can change them.
#
#   cmake -DPOCO_EXECUTABLE=<poco> -DWORK_DIR=<dir> -P verify-pp-line-endings.cmake

foreach(_var POCO_EXECUTABLE WORK_DIR)
    if(NOT ${_var})
        message(FATAL_ERROR "verify-pp-line-endings: ${_var} is required")
    endif()
endforeach()

set(_lines
    "#define FONTERR -300"
    "#define Err_font                                     @BS@"
    "\t(FONTERR - 0) /* a comment that isn't closed here, @BS@"
    "\t\t\t   * but on the continuation line*/"
    "#define Err_spliced 7 @BS@"
    "\t+ 1"
    "#define Err_multi (FONTERR - 1) /* one"
    "   two */"
    "int main()"
    "{"
    "\tif (Err_font != -300) {"
    "\t\tprintf(\"FAIL Err_font %d\\n\", Err_font);"
    "\t\treturn 1;"
    "\t}"
    "\tif (Err_spliced != 8) {"
    "\t\tprintf(\"FAIL Err_spliced %d\\n\", Err_spliced);"
    "\t\treturn 1;"
    "\t}"
    "\tif (Err_multi != -301) {"
    "\t\tprintf(\"FAIL Err_multi %d\\n\", Err_multi);"
    "\t\treturn 1;"
    "\t}"
    "\tprintf(\"pp_line_endings: all passed\\n\");"
    "\treturn 0;"
    "}"
)
# A backslash ending a list element would escape the list's ';'.
list(JOIN _lines "\n" _text)
string(REPLACE "@BS@" "\\" _text "${_text}")
file(MAKE_DIRECTORY "${WORK_DIR}")
set(_script "${WORK_DIR}/crlf_continuation.poc")
# Not file(WRITE): on Windows it writes "\r\n" as "\r\r\n".
file(CONFIGURE OUTPUT "${_script}" CONTENT "${_text}\n" @ONLY NEWLINE_STYLE CRLF)

execute_process(
    COMMAND "${POCO_EXECUTABLE}" "${_script}"
    RESULT_VARIABLE _rc
    OUTPUT_VARIABLE _out
    ERROR_VARIABLE _err
    TIMEOUT 10
)
if(NOT _out MATCHES "pp_line_endings: all passed")
    message(FATAL_ERROR
        "verify-pp-line-endings: CRLF script failed (${_rc}):\n${_out}\n${_err}")
endif()
message(STATUS "verify-pp-line-endings: CRLF continuation and comments read as C")
