# The compiler's nesting check: ordinary nesting compiles, runaway nesting is
# refused with "stack overflow (statements too deeply nested)" rather than
# running off the machine stack.  The check must hold under AddressSanitizer
# with detect_stack_use_after_return, where locals live on a heap fake stack.
#
#   cmake -DPOCO_EXECUTABLE=<poco> -DWORK_DIR=<dir> -DMODE=accept|reject
#         -P verify-nesting.cmake
#
# accept: nesting at the limits in poco_limits.h compiles (-c): 127 nested
# if-blocks (each takes two of the 256 statement levels, the innermost
# statement the last) and 126 nested parentheses on the right of an
# assignment (the statement's expression and the right-hand side take two
# of the 128 expression levels).  The limits are counts, so every build
# allows the same.
# reject: 500 nested if-blocks fail to compile with the nesting error.

foreach(_var POCO_EXECUTABLE WORK_DIR MODE)
    if(NOT ${_var})
        message(FATAL_ERROR "verify-nesting: ${_var} is required")
    endif()
endforeach()

# One script: _ifs nested if-blocks around an expression in _parens
# nested parentheses.  Its compile's exit code goes to _rc, its output to
# _out (the error's words altered in _shown, so that a failure's report
# cannot satisfy the reject test's pass expression).
function(compile_nested _name _ifs _parens)
    string(REPEAT "\tif (x) {\n" ${_ifs} _open)
    string(REPEAT "\t}\n" ${_ifs} _close)
    string(REPEAT "(\n" ${_parens} _lp)
    string(REPEAT ")\n" ${_parens} _rp)
    set(_text "int main()\n{\n\tint x = 1;\n${_open}\tx = ${_lp}x + 1${_rp};\n${_close}\treturn 0;\n}\n")
    file(MAKE_DIRECTORY "${WORK_DIR}")
    set(_script "${WORK_DIR}/${_name}.poc")
    file(WRITE "${_script}" "${_text}")
    execute_process(
        COMMAND "${POCO_EXECUTABLE}" -c "${_script}"
        WORKING_DIRECTORY "${WORK_DIR}"
        RESULT_VARIABLE _code
        OUTPUT_VARIABLE _o
        ERROR_VARIABLE _e
        TIMEOUT 10
    )
    string(REPLACE "stack overflow" "stack-overflow" _s "${_o}${_e}")
    set(_rc "${_code}" PARENT_SCOPE)
    set(_out "${_o}${_e}" PARENT_SCOPE)
    set(_shown "${_s}" PARENT_SCOPE)
endfunction()

set(_nesting_error "stack overflow \\(statements too deeply nested\\)")
if(MODE STREQUAL "accept")
    compile_nested(nesting_ifs 127 0)
    if(NOT _rc EQUAL 0)
        message(FATAL_ERROR
            "verify-nesting: 127 nested ifs did not compile (${_rc}):\n${_shown}")
    endif()
    compile_nested(nesting_parens 0 126)
    if(NOT _rc EQUAL 0)
        message(FATAL_ERROR
            "verify-nesting: 126 nested parentheses did not compile (${_rc}):\n${_shown}")
    endif()
    message(STATUS "verify-nesting: 127 nested ifs and 126 nested parentheses compile")
elseif(MODE STREQUAL "reject")
    compile_nested(nesting_ifs_500 500 0)
    if(_rc EQUAL 0 OR NOT "${_out}" MATCHES "${_nesting_error}")
        message(FATAL_ERROR
            "verify-nesting: 500 nested ifs were not refused by the nesting check "
            "(${_rc}):\n${_shown}")
    endif()
    message(STATUS
        "verify-nesting: 500 nested ifs refused: stack overflow (statements too deeply nested)")
else()
    message(FATAL_ERROR "verify-nesting: MODE must be accept or reject")
endif()
