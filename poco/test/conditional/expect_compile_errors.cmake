# Compile each ?: misuse, or constant that cannot be evaluated, in errors/ and
# require a failed run whose output names the expected diagnostic.  A single
# test covers a group of cases so a missing fixture or an unexpected success is
# reported with the case name.
#
#   cmake -DPOCO_EXECUTABLE=<poco> -DCASE_DIR=<dir> -DGROUP=<group> -P <this>

if(NOT POCO_EXECUTABLE OR NOT CASE_DIR OR NOT GROUP)
    message(FATAL_ERROR "POCO_EXECUTABLE, CASE_DIR and GROUP are required")
endif()

# Each case is <file>@<regular expression the output must match>.
if(GROUP STREQUAL "incompatible")
    set(cases
        "int_and_pointer.poc@incompatible operand types for \\?: 'int' and 'char \\*'"
        "char_and_int_pointer.poc@incompatible operand types for \\?: 'char \\*' and 'int \\*'"
        "double_and_pointer.poc@incompatible operand types for \\?: 'double' and 'int \\*'"
        "void_and_int.poc@incompatible operand types for \\?: 'void' and 'int'"
        "struct_arms.poc@\\?: cannot select between structure values"
        "constant_condition_unselected_arm.poc@incompatible operand types for \\?: 'int' and 'char \\*'"
        "missing_colon.poc@expecting ':' in conditional expression")
elseif(GROUP STREQUAL "lvalue")
    set(cases
        "not_lvalue_assign_bare.poc@the result of \\?: is not an lvalue"
        "not_lvalue_compound.poc@the result of \\?: is not an lvalue"
        "not_lvalue_assign_paren.poc@Error in not_lvalue_assign_paren.poc near line 8"
        "not_lvalue_address.poc@Error in not_lvalue_address.poc near line 9"
        "not_lvalue_increment.poc@Error in not_lvalue_increment.poc near line 8"
        "not_lvalue_pre_increment.poc@Error in not_lvalue_pre_increment.poc near line 8")
elseif(GROUP STREQUAL "constant")
    set(cases
        "constant_enum_divide_by_zero.poc@cannot evaluate constant expression"
        "constant_array_size_divide_by_zero.poc@cannot evaluate constant expression"
        "constant_case_divide_by_zero.poc@cannot evaluate constant expression"
        "constant_selected_arm_divide_by_zero.poc@cannot evaluate constant expression"
        "constant_evaluated_operand_divide_by_zero.poc@cannot evaluate constant expression"
        "constant_modulo_by_zero.poc@cannot evaluate constant expression"
        "constant_comma_divide_by_zero.poc@cannot evaluate constant expression"
        "constant_comma_in_selected_arm_divide_by_zero.poc@cannot evaluate constant expression"
        "constant_subscript_divide_by_zero.poc@cannot evaluate constant expression"
        "constant_member_subscript_divide_by_zero.poc@cannot evaluate constant expression"
        "constant_pointer_offset_divide_by_zero.poc@cannot evaluate constant expression"
        "constant_cast_divide_by_zero.poc@cannot evaluate constant expression"
        "constant_unary_divide_by_zero.poc@cannot evaluate constant expression"
        "constant_left_of_and_divide_by_zero.poc@cannot evaluate constant expression"
        "pp_divide_by_zero.poc@division by zero in #if"
        "pp_modulo_by_zero.poc@division by zero in #if"
        "pp_evaluated_operand_divide_by_zero.poc@division by zero in #if"
        "pp_selected_arm_divide_by_zero.poc@division by zero in #if"
        "pp_elif_divide_by_zero.poc@division by zero in #if")
elseif(GROUP STREQUAL "runtime")
    # These compile, as in C, and stop at run time with the message given.
    set(cases
        "runtime_divide_by_zero.poc@Attempt to divide by zero near line 5 of runtime_divide_by_zero.poc"
        "runtime_modulo_by_zero.poc@Attempt to divide by zero near line 8 of runtime_modulo_by_zero.poc"
        "runtime_int_modulo_by_zero.poc@Attempt to divide by zero near line 6 of runtime_int_modulo_by_zero.poc"
        "runtime_char_short_modulo_by_zero.poc@Attempt to divide by zero near line 7 of runtime_char_short_modulo_by_zero.poc")
else()
    message(FATAL_ERROR "unknown GROUP '${GROUP}'")
endif()

set(failures "")
foreach(case IN LISTS cases)
    string(FIND "${case}" "@" at)
    string(SUBSTRING "${case}" 0 ${at} file)
    math(EXPR rest "${at} + 1")
    string(SUBSTRING "${case}" ${rest} -1 expected)
    if(NOT EXISTS "${CASE_DIR}/${file}")
        list(APPEND failures "${file}: fixture does not exist")
        continue()
    endif()
    execute_process(
        COMMAND "${POCO_EXECUTABLE}" "${file}"
        WORKING_DIRECTORY "${CASE_DIR}"
        RESULT_VARIABLE result
        OUTPUT_VARIABLE out
        ERROR_VARIABLE err
        TIMEOUT 10)
    set(all "${out}${err}")
    if(result EQUAL 0)
        list(APPEND failures "${file}: compiled and ran; expected an error")
    elseif(GROUP STREQUAL "runtime" AND all MATCHES "Error in ${file}")
        list(APPEND failures "${file}: a compile error; expected a run-time error: ${all}")
    elseif(NOT GROUP STREQUAL "runtime" AND NOT all MATCHES "Error in ${file}")
        list(APPEND failures "${file}: no compile error reported (exit ${result}): ${all}")
    elseif(NOT all MATCHES "${expected}")
        list(APPEND failures "${file}: expected /${expected}/ in: ${all}")
    endif()
endforeach()

if(failures)
    string(REPLACE ";" "\n  " failures "${failures}")
    message(FATAL_ERROR "conditional compile-error cases failed:\n  ${failures}")
endif()
message(STATUS "conditional ${GROUP} cases: all rejected")
