cmake_minimum_required(VERSION 3.16 FATAL_ERROR)

find_package(Threads REQUIRED)

# Windows has no <pthread.h>; the threaded tests get a small Win32 one.
if(WIN32)
    include_directories("${CMAKE_CURRENT_SOURCE_DIR}/win32_pthread")
endif()

# Nothing in this suite may read the consumer's source tree.  Animator
# compatibility audits live in src/ani_poco, where the Animator source is.

# Function to add a positive test (expects successful execution)
# Usage: add_poco_pos_test(test_name relative_path_to_poc_file)
function(add_poco_pos_test TEST_NAME POC_FILE)
    set(TEST_FILE "${CMAKE_CURRENT_SOURCE_DIR}/${POC_FILE}")
    add_test(
        NAME "poco_pos_${TEST_NAME}"
        COMMAND $<TARGET_FILE:poco_cli> "${TEST_FILE}"
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    )
    # Positive tests should succeed (return 0)
    set_tests_properties("poco_pos_${TEST_NAME}" PROPERTIES
        PASS_REGULAR_EXPRESSION "Success|success|hi|Hello"
        TIMEOUT 10
    )
endfunction()

# Function to add a negative test (expects compilation/runtime error)
# Usage: add_poco_neg_test(test_name relative_path_to_poc_file expected_error_pattern)
function(add_poco_neg_test TEST_NAME POC_FILE)
    set(TEST_FILE "${CMAKE_CURRENT_SOURCE_DIR}/${POC_FILE}")
    add_test(
        NAME "poco_neg_${TEST_NAME}"
        COMMAND $<TARGET_FILE:poco_cli> "${TEST_FILE}"
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    )
    # Negative tests should fail (non-zero return code or error message)
    set_tests_properties("poco_neg_${TEST_NAME}" PROPERTIES
        WILL_FAIL TRUE
        TIMEOUT 10
    )
endfunction()

# Function to add a general poco test with custom properties
# Usage: add_poco_test(test_name relative_path_to_poc_file)
function(add_poco_test TEST_NAME POC_FILE)
    set(TEST_FILE "${CMAKE_CURRENT_SOURCE_DIR}/${POC_FILE}")
    add_test(
        NAME "poco_${TEST_NAME}"
        COMMAND $<TARGET_FILE:poco_cli> "${TEST_FILE}"
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    )
    set_tests_properties("poco_${TEST_NAME}" PROPERTIES
        TIMEOUT 10
    )
endfunction()

# Sanitizer builds on macOS share a fixture that explicitly builds every
# registered concurrency target before any of them run.  The aggregate target
# begins empty so this scaffold is usable before the first characterization
# executable lands.
if(APPLE AND (USE_ASAN OR USE_TSAN))
    if(USE_ASAN)
        set(POCO_CONCURRENCY_SANITIZER "asan")
    else()
        set(POCO_CONCURRENCY_SANITIZER "tsan")
    endif()
    set(POCO_CONCURRENCY_FIXTURE
        "poco_concurrency_${POCO_CONCURRENCY_SANITIZER}")

    add_custom_target(poco_concurrency_tests)
    add_test(
        NAME "${POCO_CONCURRENCY_FIXTURE}_build"
        COMMAND "${CMAKE_COMMAND}" --build "${CMAKE_BINARY_DIR}"
            --target poco_concurrency_tests
    )
    set_tests_properties("${POCO_CONCURRENCY_FIXTURE}_build" PROPERTIES
        FIXTURES_SETUP "${POCO_CONCURRENCY_FIXTURE}"
        LABELS "poco_concurrency;${POCO_CONCURRENCY_SANITIZER}"
        TIMEOUT 120
    )
endif()

# Register a concurrency executable with a stable CTest label.  Configuring
# once with USE_ASAN and once with USE_TSAN exercises the same binaries under
# both runtimes without changing how the rest of the ASAN suite is registered.
function(add_poco_concurrency_test TEST_NAME TARGET_NAME)
    if(NOT TARGET "${TARGET_NAME}")
        message(FATAL_ERROR
            "Concurrency test ${TEST_NAME} references missing target ${TARGET_NAME}")
    endif()

    add_test(NAME "${TEST_NAME}" COMMAND $<TARGET_FILE:${TARGET_NAME}>)
    set_tests_properties("${TEST_NAME}" PROPERTIES
        LABELS "poco_concurrency"
        TIMEOUT 20
    )

    if(APPLE AND (USE_ASAN OR USE_TSAN))
        add_dependencies(poco_concurrency_tests "${TARGET_NAME}")
        set_tests_properties("${TEST_NAME}" PROPERTIES
            FIXTURES_REQUIRED "${POCO_CONCURRENCY_FIXTURE}"
        )
    endif()
endfunction()


###############################################################################
# Positive Tests - These should compile and run successfully
###############################################################################

add_poco_pos_test(array_1d "pos/array_1d.poc")
add_poco_pos_test(array_2d "pos/array_2d.poc")
add_poco_pos_test(array_max_dims "pos/array_max_dims.poc")
add_poco_pos_test(char_constants "pos/char_constants.poc")
add_poco_pos_test(comma_operator "pos/comma_operator.poc")
add_poco_pos_test(fnsplit_roundtrip "pos/fnsplit_roundtrip.poc")
add_poco_pos_test(for_nested "pos/for_nested.poc")
add_poco_pos_test(if_nested "pos/if_nested.poc")
add_poco_pos_test(lone_semicolons "pos/lone_semicolons.poc")
# break and continue follow C in every loop kind.  The output is checked
# exactly: the shared positive pattern also matches "hi" in a failure line.
add_poco_pos_test(loop_control "pos/loop_control.poc")
set_tests_properties(poco_pos_loop_control PROPERTIES
    PASS_REGULAR_EXPRESSION "loop_control: all passed"
    FAIL_REGULAR_EXPRESSION "FAIL "
)
add_poco_pos_test(inline_comment "pos/inline_comment.poc")
set_tests_properties(poco_pos_inline_comment PROPERTIES
    PASS_REGULAR_EXPRESSION "inline_comment: all passed"
    FAIL_REGULAR_EXPRESSION "FAIL "
)
# CRLF sources: a backslash before CRLF continues the line, and comments in a
# continued #define stay comments (Animator's errcodes.h has both).
add_test(
    NAME poco_pp_line_endings
    COMMAND "${CMAKE_COMMAND}"
        "-DPOCO_EXECUTABLE=$<TARGET_FILE:poco_cli>"
        "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/pp_line_endings"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/pp_line_endings/verify-pp-line-endings.cmake"
)
set_tests_properties(poco_pp_line_endings PROPERTIES TIMEOUT 20)
# The nesting limits refuse runaway nesting and accept everything up to the
# limits, also under ASan with detect_stack_use_after_return (harmless
# elsewhere).  See nesting/verify-nesting.cmake.
foreach(_mode accept reject)
    foreach(_uar "" _asan_uar)
        set(_name "poco_nesting_${_mode}${_uar}")
        add_test(
            NAME ${_name}
            COMMAND "${CMAKE_COMMAND}"
                "-DPOCO_EXECUTABLE=$<TARGET_FILE:poco_cli>"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/nesting${_uar}"
                "-DMODE=${_mode}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/nesting/verify-nesting.cmake"
        )
        set_tests_properties(${_name} PROPERTIES TIMEOUT 20)
        if(_mode STREQUAL "reject")
            set_tests_properties(${_name} PROPERTIES
                PASS_REGULAR_EXPRESSION "stack overflow \\(statements too deeply nested\\)")
        endif()
        if(_uar)
            set_tests_properties(${_name} PROPERTIES
                ENVIRONMENT "ASAN_OPTIONS=detect_stack_use_after_return=1")
        endif()
    endforeach()
endforeach()
# Every recursive construct has an explicit depth limit (PO_MAX_*_NESTING in
# poco_limits.h), the same in every build: scripts nested to a limit compile,
# one level more is refused naming the construct, the refusal is an error and
# not a crash, and a compile at every limit fits a 512 KB thread stack, as does
# the deepest nesting of all of them together that the combined limit allows.
add_executable(poco_nesting_limits nesting/nesting_limits.c)
target_include_directories(poco_nesting_limits PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src")
target_link_libraries(poco_nesting_limits PRIVATE Poco::poco Threads::Threads)
foreach(_case
        "declarator-parens=poco_nested_declarator_parens_report_an_error_not_a_crash"
        "struct-definitions=poco_nested_struct_definitions_report_an_error_not_a_crash"
        "memory-safe=poco_deep_nesting_below_the_limits_is_memory_safe"
        "same-in-every-build=poco_nesting_limits_are_the_same_in_every_build"
        "five-parens=poco_five_nested_parens_compile_in_an_optimised_build"
        "stack-512k=poco_nesting_at_every_limit_fits_a_512k_thread_stack"
        "combined-stack-512k=poco_combined_nesting_fits_a_512k_thread_stack"
        "reports-construct=poco_nesting_over_the_limit_reports_the_construct")
    string(REPLACE "=" ";" _case "${_case}")
    list(GET _case 0 _limits_mode)
    list(GET _case 1 _limits_test)
    add_test(NAME ${_limits_test} COMMAND $<TARGET_FILE:poco_nesting_limits> ${_limits_mode})
    set_tests_properties(${_limits_test} PROPERTIES TIMEOUT 60)
endforeach()
add_poco_pos_test(pointer_return "pos/pointer_return.poc")
add_poco_pos_test(sprintf_variadic "pos/sprintf_variadic.poc")
add_poco_pos_test(struct_nested "pos/struct_nested.poc")
add_poco_pos_test(struct_semicolons "pos/struct_semicolons.poc")
add_poco_pos_test(struct_union_enum "pos/struct_union_enum.poc")
add_poco_pos_test(token_long_idents "pos/token_long_idents.poc")
add_poco_pos_test(crlf_line_splice "pos/crlf_line_splice.poc")
add_poco_pos_test(ptrdiff_index "pos/ptrdiff_index.poc")


###############################################################################
# Negative Tests - These should fail to compile or produce errors
###############################################################################

add_poco_neg_test(addr_dot_ampersand "neg/addr_dot_ampersand.poc")
add_poco_neg_test(addr_dot_deref "neg/addr_dot_deref.poc")
add_poco_neg_test(addr_in_decl "neg/addr_in_decl.poc")
add_poco_neg_test(addr_of_addr "neg/addr_of_addr.poc")
add_poco_neg_test(array_as_number "neg/array_as_number.poc")
add_poco_neg_test(call_array_as_func "neg/call_array_as_func.poc")
add_poco_neg_test(call_int_as_func "neg/call_int_as_func.poc")
add_poco_neg_test(cast_ptr_to_func "neg/cast_ptr_to_func.poc")
add_poco_neg_test(char_in_param_list "neg/char_in_param_list.poc")
add_poco_neg_test(char_to_ptr "neg/char_to_ptr.poc")
add_poco_neg_test(comma_not_lvalue "neg/comma_not_lvalue.poc")
add_poco_neg_test(comma_variadic_arg_error "neg/comma_variadic_arg_error.poc")
add_poco_neg_test(dollar_in_name_01 "neg/dollar_in_name_01.poc")
add_poco_neg_test(dollar_in_name_02 "neg/dollar_in_name_02.poc")
add_poco_neg_test(dollar_in_name_03 "neg/dollar_in_name_03.poc")
add_poco_neg_test(dollar_in_name_04 "neg/dollar_in_name_04.poc")
add_poco_neg_test(else_no_body "neg/else_no_body.poc")
add_poco_neg_test(expect_bool_expr "neg/expect_bool_expr.poc")
add_poco_neg_test(func_as_number "neg/func_as_number.poc")
add_poco_neg_test(if_no_body "neg/if_no_body.poc")
add_poco_neg_test(param_count_0_of_1 "neg/param_count_0_of_1.poc")
add_poco_neg_test(param_count_1_of_2 "neg/param_count_1_of_2.poc")
add_poco_neg_test(param_count_2_of_3 "neg/param_count_2_of_3.poc")
add_poco_neg_test(param_count_3_of_4 "neg/param_count_3_of_4.poc")
add_poco_neg_test(param_count_4_of_5 "neg/param_count_4_of_5.poc")
add_poco_neg_test(stack_overflow "neg/stack_overflow.poc")
add_poco_neg_test(string_multiline_02 "neg/string_multiline_02.poc")
add_poco_neg_test(string_multiline_03 "neg/string_multiline_03.poc")
add_poco_neg_test(string_unterminated "neg/string_unterminated.poc")
add_poco_neg_test(struct_arrow_on_val "neg/struct_arrow_on_val.poc")
add_poco_neg_test(struct_bad_indirect "neg/struct_bad_indirect.poc")
add_poco_neg_test(struct_bad_member "neg/struct_bad_member.poc")
add_poco_neg_test(struct_as_var_name "neg/struct_as_var_name.poc")
add_poco_neg_test(struct_comma_semi "neg/struct_comma_semi.poc")
add_poco_neg_test(struct_dot_on_ptr "neg/struct_dot_on_ptr.poc")
add_poco_neg_test(struct_in_for_loop "neg/struct_in_for_loop.poc")
add_poco_neg_test(struct_in_parens "neg/struct_in_parens.poc")
add_poco_neg_test(struct_keyword_dup "neg/struct_keyword_dup.poc")
add_poco_neg_test(struct_keyword_name "neg/struct_keyword_name.poc")
add_poco_neg_test(struct_member_keyword "neg/struct_member_keyword.poc")
add_poco_neg_test(struct_missing_brace "neg/struct_missing_brace.poc")
add_poco_neg_test(struct_missing_keyword "neg/struct_missing_keyword.poc")
add_poco_neg_test(struct_missing_semi "neg/struct_missing_semi.poc")
add_poco_neg_test(token_empty_file "neg/token_empty_file.poc")
add_poco_neg_test(token_main_only "neg/token_main_only.poc")
add_poco_neg_test(token_no_main "neg/token_no_main.poc")
add_poco_neg_test(token_only_comment "neg/token_only_comment.poc")
add_poco_neg_test(type_funcptr_mismatch "neg/type_funcptr_mismatch.poc")
add_poco_neg_test(type_funcptr_params "neg/type_funcptr_params.poc")
add_poco_neg_test(undefined_var "neg/undefined_var.poc")
add_poco_neg_test(void_return_value "neg/void_return_value.poc")

# Library loading error tests.  A bare WILL_FAIL cannot distinguish the
# diagnostic under test from a missing fixture, so each test matches the exact
# loader message instead.  nlib02-nlib05 need a malformed module on the search
# path and are registered beside those fixtures in src/poekit/test_libs; only
# the not-found case is fixture-free.  CMAKE_CURRENT_BINARY_DIR holds no .poe
# files, so it is a search path on which nothing can resolve.
#
# Those fixtures are built from Animator's legacy Pocorex headers, so a
# standalone `-S poco` configure registers nlib01 only.  The generic half of
# that coverage is legacy_poe_fence and external_library_image, which do run
# standalone.
add_test(
    NAME "poco_neg_lib01_not_found"
    COMMAND $<TARGET_FILE:poco_cli> "${CMAKE_CURRENT_SOURCE_DIR}/neg/nlib01.poc"
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
)
set_tests_properties("poco_neg_lib01_not_found" PROPERTIES
    PASS_REGULAR_EXPRESSION "'nonexistent_library' not found in search paths"
    TIMEOUT 10
)


###############################################################################
# General Tests - Various poco scripts in the root test directory
###############################################################################

add_poco_test(hello "hello.poc")
add_poco_test(array "array.poc")
add_poco_test(ffi_01 "po_ffi_01.poc")

# STRERROR.POC sat unregistered next to the suite it belongs to.  It is the
# only script that reads the buffer strerror() returns, which now lives on the
# VM rather than in a file-scope static, so assert on the text and not just on
# the exit status: a binding handing back a pointer to the wrong buffer exits
# zero.
add_poco_test(strerror "STRERROR.POC")
set_tests_properties("poco_strerror" PROPERTIES
    PASS_REGULAR_EXPRESSION "Err -002 = Trying to use a NULL pointer"
)

# The standalone compiler writes the canonical source-less program image.
# Exercise explicit compile/output, output-implies-compile, and syntax-check
# modes through the installed CLI surface.
add_test(
    NAME poco_cli_compile_to_binary
    COMMAND "${CMAKE_COMMAND}"
        "-DPOCO_EXECUTABLE=$<TARGET_FILE:poco_cli>"
        "-DPOCO_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/cli_compile/compile_to_binary.poc"
        "-DPOCO_INVALID_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/cli_compile/invalid.poc"
        "-DPOCO_OUTPUT=${CMAKE_CURRENT_BINARY_DIR}/cli_compile/compile_to_binary.pex"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cli_compile/verify-compile-to-binary.cmake"
)
set_tests_properties(poco_cli_compile_to_binary PROPERTIES TIMEOUT 10)

# Input type is determined from the full eight-byte container magic rather
# than the filename.  Exercise source/binary output parity, renamed inputs, and
# each public image-validation failure through the installed CLI surface.
add_test(
    NAME poco_cli_detect_and_run_binary
    COMMAND "${CMAKE_COMMAND}"
        "-DPOCO_EXECUTABLE=$<TARGET_FILE:poco_cli>"
        "-DPOCO_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/cli_binary/detect_and_run.poc"
        "-DPOCO_FIXTURE_DIR=${CMAKE_CURRENT_BINARY_DIR}/cli_binary"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cli_binary/verify-detect-and-run.cmake"
)
set_tests_properties(poco_cli_detect_and_run_binary PROPERTIES TIMEOUT 10)

# Compiling the same source twice must give the same bytes.  A type
# component's unused dimension slot once carried stack garbage (often a host
# pointer) into the image, so every compile differed and leaked addresses.
add_test(
    NAME poco_cli_reproducible_image
    COMMAND "${CMAKE_COMMAND}"
        "-DPOCO_EXECUTABLE=$<TARGET_FILE:poco_cli>"
        "-DPOCO_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/cli_reproducible/reproducible.poc"
        "-DPOCO_OUTPUT_DIR=${CMAKE_CURRENT_BINARY_DIR}/cli_reproducible"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cli_reproducible/verify-reproducible.cmake"
)
set_tests_properties(poco_cli_reproducible_image PROPERTIES TIMEOUT 20)

# Include search is configurable from the command line, not only from an
# embedding host.  Exercise every spelling of the flag, accumulation order, the
# source directory's precedence, and the missing-argument usage error.
add_test(
    NAME poco_cli_include_path
    COMMAND "${CMAKE_COMMAND}"
        "-DPOCO_EXECUTABLE=$<TARGET_FILE:poco_cli>"
        "-DPOCO_FIXTURE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/cli_include_path"
        "-DPOCO_OUTPUT=${CMAKE_CURRENT_BINARY_DIR}/cli_include_path/main.pex"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cli_include_path/verify-include-path.cmake"
)
set_tests_properties(poco_cli_include_path PROPERTIES TIMEOUT 20)

# The internal serialization hash helper is the single entry point for source
# addresses and image integrity. Check published BLAKE3 vectors, including a
# multi-chunk input that exercises Apple ARM's NEON hash_many path.
add_executable(poco_blake3_vectors blake3_vectors/blake3_vectors.c)
target_include_directories(poco_blake3_vectors PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../src"
)
target_link_libraries(poco_blake3_vectors PRIVATE Poco::poco)
add_test(NAME poco_blake3_vectors COMMAND $<TARGET_FILE:poco_blake3_vectors>)
set_tests_properties(poco_blake3_vectors PROPERTIES TIMEOUT 10)

# On Apple ARM, run the identical vectors through a separately compiled
# portable-only reference target. Both tests asserting the same published
# digest is a direct dispatch-versus-portable agreement gate.
if(POCO_BLAKE3_HAS_NEON)
    add_executable(poco_blake3_vectors_portable
        blake3_vectors/blake3_vectors.c
        ../third_party/blake3/blake3.c
        ../third_party/blake3/blake3_dispatch.c
        ../third_party/blake3/blake3_portable.c
    )
    target_compile_definitions(poco_blake3_vectors_portable PRIVATE
        POCO_BLAKE3_PORTABLE_FIXTURE=1
        BLAKE3_USE_NEON=0
        BLAKE3_NO_SSE2
        BLAKE3_NO_SSE41
        BLAKE3_NO_AVX2
        BLAKE3_NO_AVX512
    )
    target_include_directories(poco_blake3_vectors_portable PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/blake3"
    )
    set_target_properties(poco_blake3_vectors_portable PROPERTIES
        C_STANDARD 99
        C_STANDARD_REQUIRED YES
        C_EXTENSIONS NO
    )
    add_test(NAME poco_blake3_vectors_portable
        COMMAND $<TARGET_FILE:poco_blake3_vectors_portable>
    )
    set_tests_properties(poco_blake3_vectors_portable PROPERTIES TIMEOUT 10)
endif()

# The bytecode envelope is payload-agnostic framing around an opaque image.
# Gate its exact canonical bytes, strict format-version match, and both BLAKE3
# hash paths before the program-image codec begins consuming it.
add_executable(poco_bytecode_envelope
    bytecode_envelope/bytecode_envelope.c
)
target_include_directories(poco_bytecode_envelope PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../src"
)
target_link_libraries(poco_bytecode_envelope PRIVATE Poco::poco)
add_test(NAME poco_bytecode_envelope
    COMMAND $<TARGET_FILE:poco_bytecode_envelope>
)
set_tests_properties(poco_bytecode_envelope PROPERTIES TIMEOUT 10)

# The fixed envelope header exposes the selected debug tier without decoding
# the program image. Minimal archives retain name/hash/line mappings but omit
# the physical path; extended archives round-trip that path for the debugger.
add_executable(poco_debug_metadata
    debug_metadata/debug_metadata.c
)
target_compile_definitions(poco_debug_metadata PRIVATE
    POCO_DEBUG_METADATA_SOURCE="${CMAKE_CURRENT_SOURCE_DIR}/debug_metadata/debug_metadata.poc"
)
target_include_directories(poco_debug_metadata PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../src"
)
target_link_libraries(poco_debug_metadata PRIVATE Poco::poco poco_ffi)
add_test(NAME poco_debug_metadata COMMAND $<TARGET_FILE:poco_debug_metadata>)
set_tests_properties(poco_debug_metadata PROPERTIES TIMEOUT 10)

add_executable(poco_multi_unit_compile
    multi_unit_compile/multi_unit_compile.c
)
target_compile_definitions(poco_multi_unit_compile PRIVATE
    POCO_MULTI_UNIT_0="${CMAKE_CURRENT_SOURCE_DIR}/multi_unit_compile/unit0.poc"
    POCO_MULTI_UNIT_1="${CMAKE_CURRENT_SOURCE_DIR}/multi_unit_compile/unit1.poc"
    POCO_MULTI_UNIT_INVALID="${CMAKE_CURRENT_SOURCE_DIR}/multi_unit_compile/invalid.poc"
    POCO_MULTI_UNIT_LINK_0="${CMAKE_CURRENT_SOURCE_DIR}/multi_unit_compile/link0.poc"
    POCO_MULTI_UNIT_LINK_1="${CMAKE_CURRENT_SOURCE_DIR}/multi_unit_compile/link1.poc"
    POCO_MULTI_UNIT_DUP_FUNCTION_0="${CMAKE_CURRENT_SOURCE_DIR}/multi_unit_compile/duplicate_function0.poc"
    POCO_MULTI_UNIT_DUP_FUNCTION_1="${CMAKE_CURRENT_SOURCE_DIR}/multi_unit_compile/duplicate_function1.poc"
    POCO_MULTI_UNIT_DUP_GLOBAL_0="${CMAKE_CURRENT_SOURCE_DIR}/multi_unit_compile/duplicate_global0.poc"
    POCO_MULTI_UNIT_DUP_GLOBAL_1="${CMAKE_CURRENT_SOURCE_DIR}/multi_unit_compile/duplicate_global1.poc"
    POCO_MULTI_UNIT_DUP_KIND_0="${CMAKE_CURRENT_SOURCE_DIR}/multi_unit_compile/duplicate_kind0.poc"
    POCO_MULTI_UNIT_DUP_KIND_1="${CMAKE_CURRENT_SOURCE_DIR}/multi_unit_compile/duplicate_kind1.poc"
    POCO_MULTI_UNIT_MAIN_0="${CMAKE_CURRENT_SOURCE_DIR}/multi_unit_compile/multiple_main0.poc"
    POCO_MULTI_UNIT_MAIN_1="${CMAKE_CURRENT_SOURCE_DIR}/multi_unit_compile/multiple_main1.poc"
    POCO_MULTI_UNIT_MISSING_PROTO_0="${CMAKE_CURRENT_SOURCE_DIR}/multi_unit_compile/missing_prototype0.poc"
    POCO_MULTI_UNIT_MISSING_PROTO_1="${CMAKE_CURRENT_SOURCE_DIR}/multi_unit_compile/missing_prototype1.poc"
    POCO_MULTI_UNIT_USE_LEAF="${CMAKE_CURRENT_SOURCE_DIR}/multi_unit_compile/use_leaf.poc"
    POCO_MULTI_UNIT_USE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/multi_unit_compile/use_root.poc"
    POCO_MULTI_UNIT_USE_MATCH="${CMAKE_CURRENT_SOURCE_DIR}/multi_unit_compile/use_matching_root.poc"
    POCO_MULTI_UNIT_USE_MISMATCH="${CMAKE_CURRENT_SOURCE_DIR}/multi_unit_compile/use_mismatch_root.poc"
    POCO_MULTI_UNIT_USE_HIDDEN="${CMAKE_CURRENT_SOURCE_DIR}/multi_unit_compile/use_hidden_root.poc"
    POCO_MULTI_UNIT_USE_CYCLE="${CMAKE_CURRENT_SOURCE_DIR}/multi_unit_compile/use_cycle_a.poc"
    POCO_MULTI_UNIT_USE_HOST_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/multi_unit_compile/use_host_root.poc"
    POCO_MULTI_UNIT_USE_HOST_DIR="${CMAKE_CURRENT_SOURCE_DIR}/multi_unit_compile/use_include/"
)
target_include_directories(poco_multi_unit_compile PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
)
target_link_libraries(poco_multi_unit_compile PRIVATE Poco::poco poco_ffi)
add_test(NAME poco_multi_unit_compile COMMAND $<TARGET_FILE:poco_multi_unit_compile>)
set_tests_properties(poco_multi_unit_compile PROPERTIES
    LABELS "poco_multi_source"
    TIMEOUT 10
)

add_executable(poco_struct_agreement
    struct_agreement/struct_agreement.c
)
target_compile_definitions(poco_struct_agreement PRIVATE
    POCO_STRUCT_AGREEMENT_DIR="${CMAKE_CURRENT_SOURCE_DIR}/struct_agreement/"
)
target_include_directories(poco_struct_agreement PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
)
target_link_libraries(poco_struct_agreement PRIVATE Poco::poco poco_ffi)
add_test(NAME poco_struct_agreement COMMAND $<TARGET_FILE:poco_struct_agreement>)
set_tests_properties(poco_struct_agreement PROPERTIES
    LABELS "poco_multi_source"
    TIMEOUT 10
)

add_test(
    NAME poco_pragma_use_cli
    COMMAND $<TARGET_FILE:poco_cli>
        "${CMAKE_CURRENT_SOURCE_DIR}/multi_unit_compile/use_root.poc"
)
set_tests_properties(poco_pragma_use_cli PROPERTIES
    LABELS "poco_multi_source"
    PASS_REGULAR_EXPRESSION "Return value: 15"
    TIMEOUT 10
)

# End-to-end CLI coverage for the complete multi-source linking contract.  The
# API-level test above checks the linker internals; this matrix keeps the user
# surfaces (listed sources, pragma use, persisted images, and the debugger) in
# lockstep with those semantics.
set(POCO_LINKING_FIXTURES "${CMAKE_CURRENT_SOURCE_DIR}/linking_matrix")

add_test(
    NAME poco_linking_compile_header
    COMMAND "${CMAKE_COMMAND}"
        "-DPOCO_EXECUTABLE=$<TARGET_FILE:poco_cli>"
        "-DPOCO_MAIN=${POCO_LINKING_FIXTURES}/listed_main.poc"
        "-DPOCO_LIBRARY=${POCO_LINKING_FIXTURES}/library.poc"
        "-DPOCO_FIXTURE_DIR=${CMAKE_CURRENT_BINARY_DIR}/linking_matrix/compile"
        -P "${POCO_LINKING_FIXTURES}/verify-compiled-list.cmake"
)

add_test(
    NAME poco_linking_direct_list
    COMMAND $<TARGET_FILE:poco_cli>
        "${POCO_LINKING_FIXTURES}/listed_main.poc"
        "${POCO_LINKING_FIXTURES}/library.poc"
)
set_tests_properties(poco_linking_direct_list PROPERTIES
    PASS_REGULAR_EXPRESSION "Return value: 42"
)

add_test(
    NAME poco_linking_use_no_header
    COMMAND $<TARGET_FILE:poco_cli>
        "${POCO_LINKING_FIXTURES}/use_no_header.poc"
)
set_tests_properties(poco_linking_use_no_header PROPERTIES
    PASS_REGULAR_EXPRESSION "Return value: 42"
)

add_test(
    NAME poco_linking_use_matching_header
    COMMAND $<TARGET_FILE:poco_cli>
        "${POCO_LINKING_FIXTURES}/use_matching_header.poc"
)
set_tests_properties(poco_linking_use_matching_header PROPERTIES
    PASS_REGULAR_EXPRESSION "Return value: 42"
)

add_test(
    NAME poco_linking_use_mismatched_header
    COMMAND $<TARGET_FILE:poco_cli>
        "${POCO_LINKING_FIXTURES}/use_mismatched_header.poc"
)
set_tests_properties(poco_linking_use_mismatched_header PROPERTIES WILL_FAIL TRUE)

add_test(
    NAME poco_linking_duplicate_external
    COMMAND $<TARGET_FILE:poco_cli>
        "${POCO_LINKING_FIXTURES}/duplicate_a.poc"
        "${POCO_LINKING_FIXTURES}/duplicate_b.poc"
)
set_tests_properties(poco_linking_duplicate_external PROPERTIES WILL_FAIL TRUE)

add_test(
    NAME poco_linking_same_named_static
    COMMAND $<TARGET_FILE:poco_cli>
        "${POCO_LINKING_FIXTURES}/static_main.poc"
        "${POCO_LINKING_FIXTURES}/static_library.poc"
)
set_tests_properties(poco_linking_same_named_static PROPERTIES
    PASS_REGULAR_EXPRESSION "Return value: 42"
)

add_test(
    NAME poco_linking_zero_main_run
    COMMAND $<TARGET_FILE:poco_cli>
        "${POCO_LINKING_FIXTURES}/library_only_a.poc"
        "${POCO_LINKING_FIXTURES}/library_only_b.poc"
)
set_tests_properties(poco_linking_zero_main_run PROPERTIES WILL_FAIL TRUE)

add_test(
    NAME poco_linking_library_check
    COMMAND $<TARGET_FILE:poco_cli> -c
        "${POCO_LINKING_FIXTURES}/library_only_a.poc"
        "${POCO_LINKING_FIXTURES}/library_only_b.poc"
)

add_test(
    NAME poco_linking_multiple_main
    COMMAND $<TARGET_FILE:poco_cli>
        "${POCO_LINKING_FIXTURES}/main_a.poc"
        "${POCO_LINKING_FIXTURES}/main_b.poc"
)
set_tests_properties(poco_linking_multiple_main PROPERTIES WILL_FAIL TRUE)

add_test(
    NAME poco_linking_multifile_debugger
    COMMAND "${CMAKE_COMMAND}"
        "-DPOCO_EXECUTABLE=$<TARGET_FILE:poco_cli>"
        "-DPOCO_MAIN=${POCO_LINKING_FIXTURES}/debug_main.poc"
        "-DPOCO_LIBRARY=${POCO_LINKING_FIXTURES}/debug_library.poc"
        "-DPOCO_HEADER=${POCO_LINKING_FIXTURES}/debug_library.h"
        "-DPOCO_COMMANDS=${POCO_LINKING_FIXTURES}/debug-commands.txt"
        "-DPOCO_FIXTURE_DIR=${CMAKE_CURRENT_BINARY_DIR}/linking_matrix/debugger"
        -P "${POCO_LINKING_FIXTURES}/verify-multifile-debugger.cmake"
)

add_test(
    NAME poco_linking_use_cycle
    COMMAND $<TARGET_FILE:poco_cli>
        "${POCO_LINKING_FIXTURES}/cycle_a.poc"
)
set_tests_properties(poco_linking_use_cycle PROPERTIES WILL_FAIL TRUE)

add_test(
    NAME poco_linking_use_list_dedup
    COMMAND $<TARGET_FILE:poco_cli>
        "${POCO_LINKING_FIXTURES}/dedup_root.poc"
        "${POCO_LINKING_FIXTURES}/dedup_library.poc"
)
set_tests_properties(poco_linking_use_list_dedup PROPERTIES
    PASS_REGULAR_EXPRESSION "Return value: 42"
)

set_tests_properties(
    poco_linking_compile_header
    poco_linking_direct_list
    poco_linking_use_no_header
    poco_linking_use_matching_header
    poco_linking_use_mismatched_header
    poco_linking_duplicate_external
    poco_linking_same_named_static
    poco_linking_zero_main_run
    poco_linking_library_check
    poco_linking_multiple_main
    poco_linking_multifile_debugger
    poco_linking_use_cycle
    poco_linking_use_list_dedup
    PROPERTIES
        LABELS "poco_linking;poco_multi_source"
        TIMEOUT 15
)

# Debug sessions stop synchronously before a mapped line's first opcode while
# detached and breakpoint-free runs retain the ordinary result/output stream.
add_executable(poco_debug_breakpoints
    debug_breakpoints/debug_breakpoints.c
)
target_compile_definitions(poco_debug_breakpoints PRIVATE
    POCO_DEBUG_BREAKPOINT_SOURCE="${CMAKE_CURRENT_SOURCE_DIR}/debug_breakpoints/debug_breakpoints.poc"
)
target_link_libraries(poco_debug_breakpoints PRIVATE Poco::poco)
set_target_properties(poco_debug_breakpoints PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED YES
)
add_test(NAME poco_debug_breakpoints COMMAND $<TARGET_FILE:poco_debug_breakpoints>)
set_tests_properties(poco_debug_breakpoints PROPERTIES TIMEOUT 10)

# Step-into follows nested Poco calls, next-over waits for the starting call
# depth, and continue resumes ordinary execution until a breakpoint or exit.
add_executable(poco_debug_stepping
    debug_stepping/debug_stepping.c
)
target_compile_definitions(poco_debug_stepping PRIVATE
    POCO_DEBUG_STEPPING_SOURCE="${CMAKE_CURRENT_SOURCE_DIR}/debug_stepping/debug_stepping.poc"
)
target_link_libraries(poco_debug_stepping PRIVATE Poco::poco)
set_target_properties(poco_debug_stepping PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED YES
)
add_test(NAME poco_debug_stepping COMMAND $<TARGET_FILE:poco_debug_stepping>)
set_tests_properties(poco_debug_stepping PROPERTIES TIMEOUT 10)

# Extended images expose typed live locals while minimal images do not; both
# retain source-line call stacks for backtraces.
add_executable(poco_debug_inspection
    debug_inspection/debug_inspection.c
)
target_compile_definitions(poco_debug_inspection PRIVATE
    POCO_DEBUG_INSPECTION_SOURCE="${CMAKE_CURRENT_SOURCE_DIR}/debug_inspection/debug_inspection.poc"
)
target_link_libraries(poco_debug_inspection PRIVATE Poco::poco)
set_target_properties(poco_debug_inspection PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED YES
)
add_test(NAME poco_debug_inspection COMMAND $<TARGET_FILE:poco_debug_inspection>)
set_tests_properties(poco_debug_inspection PROPERTIES TIMEOUT 10)

# The standalone debugger is driven entirely through stdin. Exercise source
# compilation, extended-image loading, break/step/next/inspection commands,
# and refusal when the external source no longer matches its stored hash.
add_test(
    NAME poco_cli_interactive_debugger
    COMMAND "${CMAKE_COMMAND}"
        "-DPOCO_EXECUTABLE=$<TARGET_FILE:poco_cli>"
        "-DPOCO_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/cli_debugger/interactive_debugger.poc"
        "-DPOCO_COMMANDS=${CMAKE_CURRENT_SOURCE_DIR}/cli_debugger/commands.txt"
        "-DPOCO_FIXTURE_DIR=${CMAKE_CURRENT_BINARY_DIR}/cli_debugger"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cli_debugger/verify-interactive-debugger.cmake"
)
set_tests_properties(poco_cli_interactive_debugger PROPERTIES TIMEOUT 15)

add_test(
    NAME poco_cli_debug_level
    COMMAND "${CMAKE_COMMAND}"
        "-DPOCO_EXECUTABLE=$<TARGET_FILE:poco_cli>"
        "-DPOCO_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/debug_metadata/debug_metadata.poc"
        "-DPOCO_FIXTURE_DIR=${CMAKE_CURRENT_BINARY_DIR}/debug_metadata"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/debug_metadata/verify-cli-debug-level.cmake"
)
set_tests_properties(poco_cli_debug_level PROPERTIES TIMEOUT 10)

add_executable(poco_program_image_roundtrip
    program_image_roundtrip/program_image_roundtrip.c
)
target_include_directories(poco_program_image_roundtrip PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../src"
    "${CMAKE_CURRENT_SOURCE_DIR}/support"
)
target_link_libraries(poco_program_image_roundtrip PRIVATE Poco::poco)
add_test(NAME poco_program_image_roundtrip
    COMMAND $<TARGET_FILE:poco_program_image_roundtrip>
)
set_tests_properties(poco_program_image_roundtrip PROPERTIES TIMEOUT 10)

add_executable(poco_program_image_portable_structs
    program_image_portable_structs/program_image_portable_structs.c
)
target_include_directories(poco_program_image_portable_structs PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../src"
    "${CMAKE_CURRENT_SOURCE_DIR}/support"
)
target_link_libraries(poco_program_image_portable_structs PRIVATE Poco::poco poco_ffi)
add_test(NAME poco_program_image_portable_structs
    COMMAND $<TARGET_FILE:poco_program_image_portable_structs>
)
set_tests_properties(poco_program_image_portable_structs PROPERTIES TIMEOUT 10)

# Extended debug metadata uses the same endian-explicit image and abstract
# struct schema as the portable program image.  Compare every decoded field and
# reject unknown types specifically inside the debug-locals section.
add_executable(poco_program_image_portable_debug
    program_image_portable_debug/program_image_portable_debug.c
)
target_compile_definitions(poco_program_image_portable_debug PRIVATE
    POCO_PORTABLE_DEBUG_SOURCE="${CMAKE_CURRENT_SOURCE_DIR}/debug_metadata/debug_metadata.poc"
)
target_include_directories(poco_program_image_portable_debug PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../src"
    "${CMAKE_CURRENT_SOURCE_DIR}/support"
)
target_link_libraries(poco_program_image_portable_debug PRIVATE Poco::poco poco_ffi)
add_test(NAME poco_program_image_portable_debug
    COMMAND $<TARGET_FILE:poco_program_image_portable_debug>
)
set_tests_properties(poco_program_image_portable_debug PROPERTIES TIMEOUT 10)

add_executable(poco_serialization_api
	serialization_api/serialization_api.c
)
target_include_directories(poco_serialization_api PRIVATE
	"${CMAKE_CURRENT_SOURCE_DIR}/../src"
	"${CMAKE_CURRENT_SOURCE_DIR}/support"
)
target_link_libraries(poco_serialization_api PRIVATE Poco::poco)
add_test(NAME poco_serialization_api
	COMMAND $<TARGET_FILE:poco_serialization_api>
)
set_tests_properties(poco_serialization_api PROPERTIES TIMEOUT 10)

add_executable(poco_baked_variant
	baked_variant/baked_variant.c
)
target_include_directories(poco_baked_variant PRIVATE
	"${CMAKE_CURRENT_SOURCE_DIR}/support"
)
target_link_libraries(poco_baked_variant PRIVATE Poco::poco)
add_test(NAME poco_baked_variant
	COMMAND $<TARGET_FILE:poco_baked_variant>
)
set_tests_properties(poco_baked_variant PROPERTIES TIMEOUT 10)

add_executable(poco_load_validation
	load_validation/load_validation.c
)
target_include_directories(poco_load_validation PRIVATE
	"${CMAKE_CURRENT_SOURCE_DIR}/../src"
	"${CMAKE_CURRENT_SOURCE_DIR}/support"
)
target_link_libraries(poco_load_validation PRIVATE Poco::poco)
add_test(NAME poco_load_validation
	COMMAND $<TARGET_FILE:poco_load_validation>
)
set_tests_properties(poco_load_validation PROPERTIES TIMEOUT 10)

# Compile-time ownership check for the program/activation split. This private
# test deliberately includes the internal type definition: the public
# PocoActivation handle is only exposed through the activation-pool primitive.
add_executable(poco_activation_types activation_types/activation_types.c)
target_include_directories(poco_activation_types PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src")
target_link_libraries(poco_activation_types PRIVATE Poco::poco poco_ffi)
set_target_properties(poco_activation_types PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED YES
    C_EXTENSIONS YES
)
add_test(NAME poco_activation_types COMMAND poco_activation_types)

# The libffi descriptor builder must reject malformed compiler frames without
# partially populating either lookup map, and the runtime must release those
# descriptors on every program teardown.
add_executable(poco_ffi_hardening ffi_hardening/ffi_hardening.c)
target_compile_definitions(poco_ffi_hardening PRIVATE
    POCO_FFI_HARDENING_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/ffi_hardening"
)
target_include_directories(poco_ffi_hardening PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../src"
)
target_link_libraries(poco_ffi_hardening PRIVATE Poco::poco poco_ffi)
add_test(NAME poco_ffi_hardening COMMAND $<TARGET_FILE:poco_ffi_hardening>)
set_tests_properties(poco_ffi_hardening PROPERTIES TIMEOUT 10)

# Struct descriptors recursively mirror compiler Struct_info metadata.  Keep
# their elements arrays alive with the binding and verify libffi's computed
# layout against the native ABI before struct call marshaling consumes them.
add_executable(poco_ffi_struct_type ffi_struct_type/ffi_struct_type.c)
target_include_directories(poco_ffi_struct_type PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../src"
)
target_link_libraries(poco_ffi_struct_type PRIVATE Poco::poco poco_ffi)
add_test(NAME poco_ffi_struct_type COMMAND $<TARGET_FILE:poco_ffi_struct_type>)
set_tests_properties(poco_ffi_struct_type PROPERTIES TIMEOUT 10)

# End-to-end aggregate argument gate: compiler classification, VM transport,
# libffi by-value delivery, nested layout, and rejection of truncated bounds.
add_executable(poco_ffi_struct_args ffi_struct_args/ffi_struct_args.c)
target_include_directories(poco_ffi_struct_args PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../src"
)
target_link_libraries(poco_ffi_struct_args PRIVATE Poco::poco poco_ffi)
add_test(NAME poco_ffi_struct_args COMMAND $<TARGET_FILE:poco_ffi_struct_args>)
set_tests_properties(poco_ffi_struct_args PROPERTIES TIMEOUT 10)

# A native aggregate result lands in an activation-local aligned temp, then
# copies through a bounded lvalue.  Array elements exercise the computed-lvalue
# path while the same binding also consumes aggregate arguments by value.
add_executable(poco_ffi_struct_return ffi_struct_return/ffi_struct_return.c)
target_include_directories(poco_ffi_struct_return PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../src"
)
target_link_libraries(poco_ffi_struct_return PRIVATE Poco::poco poco_ffi)
add_test(NAME poco_ffi_struct_return COMMAND $<TARGET_FILE:poco_ffi_struct_return>)
set_tests_properties(poco_ffi_struct_return PROPERTIES TIMEOUT 10)

# Host aggregate bindings use real by-value vec/quat/matrix signatures.  Their
# results can be delivered through contracted writable borrowed spans, and an
# interior pointer with too little remaining capacity must fail before native
# code runs.
add_executable(poco_ffi_aggregate_bindings
    ffi_aggregate_bindings/ffi_aggregate_bindings.c
)
target_link_libraries(poco_ffi_aggregate_bindings PRIVATE Poco::poco)
add_test(NAME poco_ffi_aggregate_bindings
    COMMAND $<TARGET_FILE:poco_ffi_aggregate_bindings>
)
set_tests_properties(poco_ffi_aggregate_bindings PROPERTIES TIMEOUT 10)

# Fixed bindings prepare their immutable cif at compile time and reuse
# activation-owned argument storage.  The counter fixture proves the repeated
# fixed path is allocation/prep free while variadic calls retain both steps.
add_executable(poco_ffi_cif_cache ffi_cif_cache/ffi_cif_cache.c)
target_include_directories(poco_ffi_cif_cache PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../src"
)
target_link_libraries(poco_ffi_cif_cache PRIVATE Poco::poco poco_ffi)
add_test(NAME poco_ffi_cif_cache COMMAND $<TARGET_FILE:poco_ffi_cif_cache>)
set_tests_properties(poco_ffi_cif_cache PROPERTIES TIMEOUT 10)

# Source float values share Poco's double compute class, but fixed native float
# parameters and results still require 4-byte libffi slots at the ABI boundary.
add_executable(poco_ffi_float_marshaling
    ffi_float_marshaling/ffi_float_marshaling.c
)
target_link_libraries(poco_ffi_float_marshaling PRIVATE Poco::poco)
add_test(NAME poco_ffi_float_marshaling
    COMMAND $<TARGET_FILE:poco_ffi_float_marshaling>
)
set_tests_properties(poco_ffi_float_marshaling PROPERTIES TIMEOUT 10)

# End-to-end ABI regression for the public extension boundary.  The fixture
# combines fixed return/call shapes with mixed dynamic varargs, then verifies
# descriptor rejection and cleanup through repeated VM lifecycles.
add_executable(poco_extension_boundary extension_boundary/extension_boundary.c)
target_compile_definitions(poco_extension_boundary PRIVATE
    POCO_EXTENSION_BOUNDARY_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/extension_boundary"
)
target_include_directories(poco_extension_boundary PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../src"
)
target_link_libraries(poco_extension_boundary PRIVATE Poco::poco poco_ffi)
add_test(NAME poco_extension_boundary COMMAND $<TARGET_FILE:poco_extension_boundary>)
set_tests_properties(poco_extension_boundary PROPERTIES TIMEOUT 10)

# Contracted native bindings retain Poco pointer spans until the final libffi
# conversion.  This host fixture exercises the public contract and borrowed
# span APIs without depending on compiler-private headers.
add_executable(poco_ffi_bounds ffi_bounds/ffi_bounds.c)
target_compile_definitions(poco_ffi_bounds PRIVATE
    POCO_FFI_BOUNDS_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/ffi_bounds"
)
target_link_libraries(poco_ffi_bounds PRIVATE Poco::poco)
add_test(NAME poco_ffi_bounds COMMAND $<TARGET_FILE:poco_ffi_bounds>)
set_tests_properties(poco_ffi_bounds PROPERTIES TIMEOUT 10)

# With poco_vm_set_untrusted_pointers() on, scripts can still read their own
# string literals but not write them, including from a deserialized program.
# Also covers struct copies checking the destination for write access and the
# source for read access.
add_executable(poco_untrusted_pointers untrusted_pointers/untrusted_pointers.c)
target_compile_definitions(poco_untrusted_pointers PRIVATE
    POCO_UNTRUSTED_POINTERS_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/untrusted_pointers"
    POCO_UNTRUSTED_POINTERS_TRACE_FILE="${CMAKE_CURRENT_BINARY_DIR}/untrusted_pointers_trace.txt"
)
target_link_libraries(poco_untrusted_pointers PRIVATE Poco::poco)
add_test(NAME poco_untrusted_pointers COMMAND $<TARGET_FILE:poco_untrusted_pointers>)
set_tests_properties(poco_untrusted_pointers PROPERTIES TIMEOUT 10)

# A run-time error names the line of the failing statement, not the next one.
add_executable(poco_trace_line trace_line/trace_line.c)
target_compile_definitions(poco_trace_line PRIVATE
    POCO_TRACE_LINE_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/trace_line"
    POCO_TRACE_LINE_TRACE_FILE="${CMAKE_CURRENT_BINARY_DIR}/trace_line_trace.txt"
)
target_link_libraries(poco_trace_line PRIVATE Poco::poco)
add_test(NAME poco_trace_line COMMAND $<TARGET_FILE:poco_trace_line>)
set_tests_properties(poco_trace_line PROPERTIES TIMEOUT 10)

add_executable(poco_line_control line_control/line_control.c)
target_link_libraries(poco_line_control PRIVATE Poco::poco)
add_test(NAME poco_line_control_preprocessor COMMAND poco_line_control preprocessor)
add_test(NAME poco_line_control_diagnostics COMMAND poco_line_control diagnostics)
add_test(NAME poco_line_control_serialized_locations COMMAND poco_line_control serialized)
set_tests_properties(poco_line_control_diagnostics PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")

# A run-time error reaches the diagnostic callback with its specific reason, the
# function, and the file and line of that function's own source unit.
add_executable(poco_runtime_error_report runtime_error_report/runtime_error_report.c)
target_compile_definitions(poco_runtime_error_report PRIVATE
    POCO_RUNTIME_ERROR_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/runtime_error_report/root.poc"
    POCO_RUNTIME_ERROR_TRACE_FILE="${CMAKE_CURRENT_BINARY_DIR}/runtime_error_report_trace.txt"
)
target_link_libraries(poco_runtime_error_report PRIVATE Poco::poco)
add_test(NAME poco_runtime_error_report COMMAND $<TARGET_FILE:poco_runtime_error_report>)
set_tests_properties(poco_runtime_error_report PROPERTIES TIMEOUT 10)

# The compiler's arena and struct caches hand out blocks aligned for any of
# Poco's types, and freeing one reads its own tag.
add_executable(poco_arena_alignment arena_alignment/arena_alignment.c)
target_include_directories(poco_arena_alignment PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src")
target_link_libraries(poco_arena_alignment PRIVATE Poco::poco poco_ffi)
add_test(NAME poco_arena_alignment COMMAND $<TARGET_FILE:poco_arena_alignment>)
set_tests_properties(poco_arena_alignment PROPERTIES TIMEOUT 10)

# An error a library routine detects is named from the table of the library
# that detected it: Poco's standard library's codes from Poco's, a host
# routine's from the host's get_errtext.
add_executable(poco_library_error_domain library_error_domain/library_error_domain.c)
target_link_libraries(poco_library_error_domain PRIVATE Poco::poco)
add_test(NAME poco_library_error_domain COMMAND $<TARGET_FILE:poco_library_error_domain>)
set_tests_properties(poco_library_error_domain PROPERTIES TIMEOUT 10)

# A '#pragma poco native' declaration compiles to a native frame with no
# address, so a program can be built without the host that provides the
# function and resolved by name -- or refused -- when it is loaded.
add_executable(poco_host_native host_native/host_native.c)
target_compile_definitions(poco_host_native PRIVATE
    POCO_HOST_NATIVE_USE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/host_native/use_root.poc"
)
target_include_directories(poco_host_native PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../src"
)
target_link_libraries(poco_host_native PRIVATE Poco::poco poco_ffi)
add_test(NAME poco_host_native COMMAND $<TARGET_FILE:poco_host_native>)
set_tests_properties(poco_host_native PROPERTIES TIMEOUT 10)

# The same region, malformed, driven through the CLI: every bad spelling of the
# argument has to come back as a diagnostic and a normal non-zero exit rather
# than a signal.
add_test(
    NAME poco_cli_native_pragma
    COMMAND "${CMAKE_COMMAND}"
        "-DPOCO_EXECUTABLE=$<TARGET_FILE:poco_cli>"
        "-DPOCO_WORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/host_native"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/host_native/verify-native-pragma.cmake"
)
set_tests_properties(poco_cli_native_pragma PROPERTIES TIMEOUT 20)

# Native host callbacks enter the Poco interpreter with explicitly typed
# values.  This fixture covers every value shape used by the Animator callback
# sites and rejects malformed callback values before execution.
add_executable(poco_callback_invoke callback_invoke/callback_invoke.c)
target_compile_definitions(poco_callback_invoke PRIVATE
    POCO_CALLBACK_INVOKE_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/callback_invoke"
)
target_include_directories(poco_callback_invoke PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../src"
)
target_link_libraries(poco_callback_invoke PRIVATE Poco::poco)
add_test(NAME poco_callback_invoke COMMAND $<TARGET_FILE:poco_callback_invoke>)
set_tests_properties(poco_callback_invoke PROPERTIES TIMEOUT 10)

# The public embedding API must let a small C host supply libraries without
# including Poco compiler control-block headers.  The executable covers the
# lifecycle rather than spawning the CLI, so it exercises the API boundary
# directly.
add_executable(poco_public_api public_api/host_api.c)
target_compile_definitions(poco_public_api PRIVATE
    POCO_PUBLIC_API_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/public_api"
)
target_link_libraries(poco_public_api PRIVATE Poco::poco)
add_test(NAME poco_public_api COMMAND $<TARGET_FILE:poco_public_api>)
set_tests_properties(poco_public_api PROPERTIES TIMEOUT 10)

# Reading a function's arity and types before calling it, so a host can reject
# a mismatched program at load.  Public headers only: the accessors exist so an
# embedder never has to reach into src/ for a signature.
add_executable(poco_function_signature function_signature/function_signature.c)
target_compile_definitions(poco_function_signature PRIVATE
    POCO_FUNCTION_SIGNATURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/function_signature/"
)
target_link_libraries(poco_function_signature PRIVATE Poco::poco)
add_test(NAME poco_function_signature COMMAND $<TARGET_FILE:poco_function_signature>)
set_tests_properties(poco_function_signature PROPERTIES TIMEOUT 10)

# The declared type behind each descriptor - base type and pointer depth -
# fresh and after an image round trip.
add_executable(poco_type_shape type_shape/type_shape.c)
target_compile_definitions(poco_type_shape PRIVATE
    POCO_TYPE_SHAPE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/type_shape/"
)
target_link_libraries(poco_type_shape PRIVATE Poco::poco)
add_test(NAME poco_type_shape COMMAND $<TARGET_FILE:poco_type_shape>)
set_tests_properties(poco_type_shape PROPERTIES TIMEOUT 10)

# The public memory entry point compiles without opening its diagnostic name.
# File compilation delegates through the same path, so successful results and
# syntax-error name/line/message details must remain identical.
add_executable(poco_compile_buffer compile_buffer/compile_buffer.c)
target_compile_definitions(poco_compile_buffer PRIVATE
    POCO_COMPILE_BUFFER_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/compile_buffer"
)
target_link_libraries(poco_compile_buffer PRIVATE Poco::poco)
add_test(NAME poco_compile_buffer COMMAND $<TARGET_FILE:poco_compile_buffer>)
set_tests_properties(poco_compile_buffer PROPERTIES
    TIMEOUT 10
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/compile_buffer"
)

# Capture deterministic single-threaded results before the runtime and compiler
# state are made concurrent.  Later phase gates include the same reference data
# header so their threaded results are checked against this exact oracle.
add_executable(poco_reference_fixtures
    reference_fixtures/reference_fixtures.c
)
target_compile_definitions(poco_reference_fixtures PRIVATE
    POCO_REFERENCE_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/reference_fixtures"
)
target_include_directories(poco_reference_fixtures PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/reference_fixtures"
    "${CMAKE_CURRENT_SOURCE_DIR}/../src"
)
target_link_libraries(poco_reference_fixtures PRIVATE Poco::poco Threads::Threads)
add_poco_concurrency_test(poco_reference_fixtures poco_reference_fixtures)

# Bindings that take no PocoVm* (the Animator shape) report through
# poco_active_builtin_error().  This gate proves that slot follows the running
# activation: two VMs stamp it concurrently without crosstalk, and a failure
# reported from one lands on that VM's run alone.
add_executable(poco_vm_scoped_builtin_error
    vm_scoped_builtin_error/vm_scoped_builtin_error.c
)
target_compile_definitions(poco_vm_scoped_builtin_error PRIVATE
    POCO_VM_SCOPED_BUILTIN_ERROR_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/vm_scoped_builtin_error"
)
target_include_directories(poco_vm_scoped_builtin_error PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../src"
)
target_link_libraries(poco_vm_scoped_builtin_error PRIVATE Poco::poco Threads::Threads)
set_target_properties(poco_vm_scoped_builtin_error PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED YES
)
add_poco_concurrency_test(poco_vm_scoped_builtin_error poco_vm_scoped_builtin_error)

# The companion to the gate above, for resources rather than status: the
# standard libraries' resource lists belong to the VM that filled them.  Two
# VMs run in sequence on one thread and the second is handed a block the first
# abandoned; it must not own it.  Against a process-global list the release
# succeeds, which is the second VM freeing the first VM's memory.
add_executable(poco_serial_vm_library_state
    serial_vm_library_state/serial_vm_library_state.c
)
target_compile_definitions(poco_serial_vm_library_state PRIVATE
    POCO_SERIAL_VM_LIBRARY_STATE_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/serial_vm_library_state"
)
target_include_directories(poco_serial_vm_library_state PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../src"
)
target_link_libraries(poco_serial_vm_library_state PRIVATE Poco::poco)
set_target_properties(poco_serial_vm_library_state PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED YES
)
add_test(NAME "poco_serial_vm_library_state" COMMAND poco_serial_vm_library_state)
set_tests_properties("poco_serial_vm_library_state" PROPERTIES TIMEOUT 60)

# Hosts own activation pooling policy.  This gate compiles one immutable
# program, concurrently acquires one activation per host thread, and repeatedly
# runs/reset/reuses those activations against the Phase-1 reference oracle.
add_executable(poco_activation_pool activation_pool/activation_pool.c)
target_compile_definitions(poco_activation_pool PRIVATE
    POCO_ACTIVATION_POOL_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/reference_fixtures"
)
target_include_directories(poco_activation_pool PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/reference_fixtures"
)
target_link_libraries(poco_activation_pool PRIVATE Poco::poco Threads::Threads)
set_target_properties(poco_activation_pool PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED YES
)
add_poco_concurrency_test(poco_activation_pool poco_activation_pool)

# The host-driven lifecycle separates global initialization from main while
# retaining the bundled activation/VM entry points as compatibility helpers.
add_executable(poco_init_run_split init_run_split/init_run_split.c)
target_compile_definitions(poco_init_run_split PRIVATE
    POCO_INIT_RUN_SPLIT_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/init_run_split"
)
target_include_directories(poco_init_run_split PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../src"
)
target_link_libraries(poco_init_run_split PRIVATE Poco::poco poco_ffi)
set_target_properties(poco_init_run_split PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED YES
)
add_test(NAME poco_init_run_split COMMAND $<TARGET_FILE:poco_init_run_split>)
set_tests_properties(poco_init_run_split PROPERTIES TIMEOUT 10)

# Host global access uses retained root-scope symbol metadata to seed and read
# persistent activation data for both compiled and deserialized programs.
add_executable(poco_global_access global_access/global_access.c)
target_compile_definitions(poco_global_access PRIVATE
    POCO_GLOBAL_ACCESS_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/global_access"
)
target_include_directories(poco_global_access PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../src"
)
target_link_libraries(poco_global_access PRIVATE Poco::poco poco_ffi)
set_target_properties(poco_global_access PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED YES
)
add_test(NAME poco_global_access COMMAND $<TARGET_FILE:poco_global_access>)
set_tests_properties(poco_global_access PROPERTIES TIMEOUT 10)

# Main-only host invocation accepts either no parameters or a copied,
# bounds-carrying argc/argv pair and never reruns global initialization.
add_executable(poco_run_main_argv run_main_argv/run_main_argv.c)
target_compile_definitions(poco_run_main_argv PRIVATE
    POCO_RUN_MAIN_ARGV_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/run_main_argv"
)
target_include_directories(poco_run_main_argv PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../src"
)
target_link_libraries(poco_run_main_argv PRIVATE Poco::poco poco_ffi)
set_target_properties(poco_run_main_argv PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED YES
)
add_test(NAME poco_run_main_argv COMMAND $<TARGET_FILE:poco_run_main_argv>)
set_tests_properties(poco_run_main_argv PROPERTIES TIMEOUT 10)

# One-shot named calls reuse the interpreter's typed callback argument layout,
# with invoke-time scalar coercion and typed return marshaling.
add_executable(poco_call_builder call_builder/call_builder.c)
target_compile_definitions(poco_call_builder PRIVATE
    POCO_CALL_BUILDER_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/call_builder"
)
target_link_libraries(poco_call_builder PRIVATE Poco::poco)
set_target_properties(poco_call_builder PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED YES
)
add_test(NAME poco_call_builder COMMAND $<TARGET_FILE:poco_call_builder>)
set_tests_properties(poco_call_builder PROPERTIES TIMEOUT 10)

# && and || evaluate the right operand only when the left one leaves the
# result undecided.  Each script ends with an out-of-bounds store when a case
# fails, so a wrong result is a non-zero exit as well as a FAIL line.
foreach(POCO_SC_CASE
        "short_circuit_and_skips_right_operand_when_left_is_false|and_skips_right_operand.poc"
        "short_circuit_or_skips_right_operand_when_left_is_true|or_skips_right_operand.poc"
        "short_circuit_evaluates_right_operand_when_needed|evaluates_right_operand_when_needed.poc"
        "short_circuit_guarded_index_does_not_fault_at_bound|guarded_index.poc"
        "short_circuit_null_guard_does_not_dereference|null_guard.poc"
        "short_circuit_result_is_int_zero_or_one_for_int_long_pointer_double|result_is_int_zero_or_one.poc"
        "short_circuit_nested_and_mixed_chains_evaluate_left_to_right|nested_and_mixed_chains.poc"
        "short_circuit_constant_left_operand_does_not_emit_side_effects|constant_left_operand.poc"
        "short_circuit_in_if_while_for_and_ternary_conditions|conditions.poc"
        "preprocessor_if_logical_operators_short_circuit|preprocessor_if.poc"
        "truth_value_of_conditions_compares_with_zero|truth_value.poc"
        "logical_not_works_on_pointer_long_and_double|logical_not.poc")
    string(REPLACE "|" ";" POCO_SC_PARTS "${POCO_SC_CASE}")
    list(GET POCO_SC_PARTS 0 POCO_SC_NAME)
    list(GET POCO_SC_PARTS 1 POCO_SC_FILE)
    add_test(
        NAME "poco_${POCO_SC_NAME}"
        COMMAND $<TARGET_FILE:poco_cli>
            "${CMAKE_CURRENT_SOURCE_DIR}/short_circuit/${POCO_SC_FILE}"
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/short_circuit"
    )
    set_tests_properties("poco_${POCO_SC_NAME}" PROPERTIES
        FAIL_REGULAR_EXPRESSION "FAIL:|Error"
        TIMEOUT 10
    )
endforeach()

# The ?: conditional operator.  Each script ends with an out-of-bounds store
# when a case fails, so a wrong result is a non-zero exit as well as a FAIL
# line.  The misuse cases are driven by expect_compile_errors.cmake, which
# requires each one to be rejected with its own diagnostic.
foreach(POCO_COND_CASE
        "conditional_selects_the_arm_by_c_truth|selects_the_arm_by_c_truth.poc"
        "conditional_evaluates_exactly_one_arm|evaluates_exactly_one_arm.poc"
        "conditional_is_right_associative_and_binds_below_or_above_assignment|right_associative_and_precedence.poc"
        "conditional_middle_operand_may_contain_a_comma|middle_operand_may_contain_a_comma.poc"
        "conditional_arithmetic_arms_use_the_usual_conversions|arithmetic_arms.poc"
        "conditional_pointer_arms_null_constant_and_void_pointer|pointer_arms.poc"
        "conditional_void_arms|void_arms.poc"
        "conditional_constant_condition_folds_and_works_in_static_initializers|constant_condition.poc"
        "preprocessor_if_accepts_the_conditional_operator|preprocessor_if.poc"
        "conditional_in_if_while_for_and_return|in_if_while_for_and_return.poc"
        "constant_int_expressions_keep_every_bit|constant_int_wider_than_a_byte.poc"
        "unevaluated_constant_operands_fold_quietly|unevaluated_operands_fold_quietly.poc")
    string(REPLACE "|" ";" POCO_COND_PARTS "${POCO_COND_CASE}")
    list(GET POCO_COND_PARTS 0 POCO_COND_NAME)
    list(GET POCO_COND_PARTS 1 POCO_COND_FILE)
    add_test(
        NAME "poco_${POCO_COND_NAME}"
        COMMAND $<TARGET_FILE:poco_cli>
            "${CMAKE_CURRENT_SOURCE_DIR}/conditional/${POCO_COND_FILE}"
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/conditional"
    )
    set_tests_properties("poco_${POCO_COND_NAME}" PROPERTIES
        PASS_REGULAR_EXPRESSION "${POCO_COND_NAME} OK"
        FAIL_REGULAR_EXPRESSION "FAIL:|Error"
        TIMEOUT 10
    )
endforeach()
foreach(POCO_COND_GROUP
        "conditional_incompatible_arms_are_a_compile_error|incompatible"
        "conditional_result_is_not_an_lvalue|lvalue"
        "evaluated_constant_operands_that_cannot_be_evaluated_are_errors|constant"
        "evaluated_constant_division_by_zero_in_code_fails_at_run_time|runtime")
    string(REPLACE "|" ";" POCO_COND_PARTS "${POCO_COND_GROUP}")
    list(GET POCO_COND_PARTS 0 POCO_COND_NAME)
    list(GET POCO_COND_PARTS 1 POCO_COND_KIND)
    add_test(
        NAME "poco_${POCO_COND_NAME}"
        COMMAND ${CMAKE_COMMAND}
            "-DPOCO_EXECUTABLE=$<TARGET_FILE:poco_cli>"
            "-DCASE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/conditional/errors"
            "-DGROUP=${POCO_COND_KIND}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/conditional/expect_compile_errors.cmake"
    )
    set_tests_properties("poco_${POCO_COND_NAME}" PROPERTIES TIMEOUT 120)
endforeach()

# A call to a variadic Poco function pops what it pushed, with variadic
# arguments of mixed sizes and nested calls.
add_test(
    NAME poco_variadic_function_calls_keep_the_stack_balanced
    COMMAND $<TARGET_FILE:poco_cli>
        "${CMAKE_CURRENT_SOURCE_DIR}/variadic/poco_function_stack_balance.poc"
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/variadic"
)
set_tests_properties(poco_variadic_function_calls_keep_the_stack_balanced PROPERTIES
    PASS_REGULAR_EXPRESSION "poco_variadic_function_calls_keep_the_stack_balanced OK"
    FAIL_REGULAR_EXPRESSION "FAIL:|Error"
    TIMEOUT 30
)

# Division and remainder: x % 0 stops as x / 0 does, and INT_MIN / -1 and
# INT_MIN % -1 give the wrapped result instead of trapping the host.
add_test(
    NAME poco_division_and_remainder_edge_cases
    COMMAND $<TARGET_FILE:poco_cli>
        "${CMAKE_CURRENT_SOURCE_DIR}/arith/division_edge_cases.poc"
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/arith"
)
set_tests_properties(poco_division_and_remainder_edge_cases PROPERTIES
    PASS_REGULAR_EXPRESSION "poco_division_edge_cases OK"
    FAIL_REGULAR_EXPRESSION "FAIL:|Error"
    TIMEOUT 10
)

# C's integer promotions and usual arithmetic conversions for the result types
# of arithmetic, shift, comparison and compound-assignment operators.
add_test(
    NAME poco_binary_operators_apply_the_integer_promotions
    COMMAND $<TARGET_FILE:poco_cli>
        "${CMAKE_CURRENT_SOURCE_DIR}/arith/integer_promotions.poc"
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/arith"
)
set_tests_properties(poco_binary_operators_apply_the_integer_promotions PROPERTIES
    PASS_REGULAR_EXPRESSION "poco_integer_promotions OK"
    FAIL_REGULAR_EXPRESSION "FAIL:|Error"
    TIMEOUT 10
)

# The public API version is 2.1.0: ?: is an additive language change.
add_test(NAME poco_api_version_is_2_1_0 COMMAND $<TARGET_FILE:poco_cli> --version)
set_tests_properties(poco_api_version_is_2_1_0 PROPERTIES
    PASS_REGULAR_EXPRESSION "^poco version 2\\.1\\.0\n"
    TIMEOUT 10
)

# An activation in library scope ACTIVATION keeps its libraries, and with them
# script malloc blocks, initialised across named calls until reset or release.
add_executable(poco_library_scope library_scope/library_scope.c)
target_compile_definitions(poco_library_scope PRIVATE
    POCO_LIBRARY_SCOPE_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/library_scope"
)
target_link_libraries(poco_library_scope PRIVATE Poco::poco)
set_target_properties(poco_library_scope PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED YES
)
add_test(NAME poco_library_scope COMMAND $<TARGET_FILE:poco_library_scope>)
set_tests_properties(poco_library_scope PROPERTIES TIMEOUT 10)

# A by-name call can be cancelled through the activation's cancel callback.
# The fixture's spin_forever() only ends when the callback says so, so the
# timeout below is this test's assertion against a call that cannot be stopped.
add_executable(poco_call_cancel call_cancel/call_cancel.c)
target_compile_definitions(poco_call_cancel PRIVATE
    POCO_CALL_CANCEL_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/call_cancel"
)
target_link_libraries(poco_call_cancel PRIVATE Poco::poco)
set_target_properties(poco_call_cancel PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED YES
)
add_test(NAME poco_call_cancel COMMAND $<TARGET_FILE:poco_call_cancel>)
set_tests_properties(poco_call_cancel PROPERTIES TIMEOUT 20)

# Call-builder pointer arguments borrow exact host spans. Direct interpreter
# reads and writes consult the same permission registry as native contracts.
add_executable(poco_call_pointer_args call_pointer_args/call_pointer_args.c)
target_compile_definitions(poco_call_pointer_args PRIVATE
    POCO_CALL_POINTER_ARGS_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/call_pointer_args"
)
target_link_libraries(poco_call_pointer_args PRIVATE Poco::poco)
set_target_properties(poco_call_pointer_args PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED YES
)
add_test(NAME poco_call_pointer_args COMMAND $<TARGET_FILE:poco_call_pointer_args>)
set_tests_properties(poco_call_pointer_args PROPERTIES TIMEOUT 10)

# Reading a float member through a struct pointer widens to a double on the
# interpreter stack, so OP_FI_VAR has to reserve a double-sized slot. It once
# reserved a float-sized one, leaving the frame four bytes short per read.
add_executable(poco_indirect_float_member indirect_float_member/indirect_float_member.c)
target_compile_definitions(poco_indirect_float_member PRIVATE
    POCO_INDIRECT_FLOAT_MEMBER_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/indirect_float_member"
)
target_link_libraries(poco_indirect_float_member PRIVATE Poco::poco)
set_target_properties(poco_indirect_float_member PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED YES
)
add_test(NAME poco_indirect_float_member COMMAND $<TARGET_FILE:poco_indirect_float_member>)
set_tests_properties(poco_indirect_float_member PROPERTIES TIMEOUT 30)

# Callers promote a float argument to double, so a float parameter's slot
# holds a double. The callee once read it as a float and saw the low half.
add_executable(poco_float_param float_param/float_param.c)
target_compile_definitions(poco_float_param PRIVATE
    POCO_FLOAT_PARAM_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/float_param"
)
target_link_libraries(poco_float_param PRIVATE Poco::poco)
set_target_properties(poco_float_param PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED YES
)
add_test(NAME poco_float_param COMMAND $<TARGET_FILE:poco_float_param>)
set_tests_properties(poco_float_param PROPERTIES TIMEOUT 30)

# The explicit standard catalog is an embedding-host feature, not the CLI's
# legacy table.  This fixture covers the real host-neutral console, string,
# memory, file, math, and path bindings, including cleanup of intentionally
# unclosed file handles after both a successful and failed program run.
add_executable(poco_standard_catalog standard_catalog/catalog.c)
target_compile_definitions(poco_standard_catalog PRIVATE
    POCO_STANDARD_CATALOG_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/standard_catalog"
)
target_link_libraries(poco_standard_catalog PRIVATE Poco::poco)
add_test(NAME poco_standard_catalog COMMAND $<TARGET_FILE:poco_standard_catalog>)
set_tests_properties(poco_standard_catalog PROPERTIES
    TIMEOUT 10
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
)

# The trusted graph capability table is intentionally just scalar ANSI math.
# Logic and bitwise operators remain language built-ins, while side-effecting
# standard-library categories and host-specific aggregate bindings stay out.
add_executable(poco_trusted_graph_table trusted_graph_table/trusted_graph_table.c)
target_link_libraries(poco_trusted_graph_table PRIVATE Poco::poco)
add_test(NAME poco_trusted_graph_table COMMAND $<TARGET_FILE:poco_trusted_graph_table>)
set_tests_properties(poco_trusted_graph_table PROPERTIES TIMEOUT 10)

# The trusted graph path must not inherit a host's numeric locale, time, or
# random state.  Compile and repeatedly run all curated scalar math bindings
# under both dot- and comma-decimal locales; unavailable optional locales are
# skipped by the executable while the mandatory C locale always runs.
add_executable(poco_deterministic_bindings
	deterministic_bindings/deterministic_bindings.c)
target_link_libraries(poco_deterministic_bindings PRIVATE Poco::poco)
add_test(NAME poco_deterministic_bindings
	COMMAND $<TARGET_FILE:poco_deterministic_bindings>)
set_tests_properties(poco_deterministic_bindings PROPERTIES TIMEOUT 20)

# The untrusted expression table retains scalar math/logic while excluding
# every script-visible FFI pointer path, including native pointer returns that
# would otherwise execute OP_CPT_TO_PPT with permissive bounds.
add_executable(poco_untrusted_expression_tier
	untrusted_expression_tier/untrusted_expression_tier.c)
target_link_libraries(poco_untrusted_expression_tier PRIVATE Poco::poco)
add_test(NAME poco_untrusted_expression_tier
	COMMAND $<TARGET_FILE:poco_untrusted_expression_tier>)
set_tests_properties(poco_untrusted_expression_tier PROPERTIES TIMEOUT 10)

# Poco owns its portability runtime.  This host intentionally exports
# incompatible Animator-style pj_* helpers; the embedded VM must still compile,
# run, and free a program without invoking them.
add_executable(poco_port_runtime port_runtime/host_collision.c)
target_compile_definitions(poco_port_runtime PRIVATE
    POCO_PORT_RUNTIME_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/port_runtime"
)
target_link_libraries(poco_port_runtime PRIVATE Poco::poco)
add_test(NAME poco_port_runtime COMMAND $<TARGET_FILE:poco_port_runtime>)
set_tests_properties(poco_port_runtime PROPERTIES TIMEOUT 10)

# Path operations are owned by Poco and must preserve the legacy script-facing
# split/merge behavior without relying on Animator file libraries.
add_executable(poco_path_operations path_operations.c)
target_include_directories(poco_path_operations PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../src"
)
target_link_libraries(poco_path_operations PRIVATE Poco::poco)
add_test(NAME poco_path_operations COMMAND $<TARGET_FILE:poco_path_operations>)
set_tests_properties(poco_path_operations PROPERTIES TIMEOUT 10)

# Generic modules use only the canonical public header and Poco::poco.  The
# fixture validates the successful load path and the module-loader outcomes
# that a host can diagnose without the legacy Animator POE ABI.
add_subdirectory(module_api)

# Module lifecycle policy is configured by an embedding host, never inferred
# from a module's dependencies.  These fixtures cover success, host rejection,
# and cleanup after a module fails validation.
add_subdirectory(module_hooks)

# Native-module lookup has fixed default precedence plus an ordered VM-owned
# extension list, including pathless in-memory compile behavior.
add_subdirectory(poe_search_path)
add_subdirectory(external_library_image)

# The final external-library CLI gate compiles the canonical hello example
# script to a source-less image, reloads its module by unresolved name, and
# substitutes invalid modules under that same name for load-time diagnostics.
add_subdirectory(cli_external_library)

# Legacy POE modules use Animator's native function-table ABI.  This fixture
# proves the generic loader rejects that ABI by default and accepts it only
# after an embedding host explicitly opts into the compatibility policy.
add_subdirectory(legacy_poe_fence)

# The canonical embedding header must compile for C and C++ consumers using
# only Poco's installed include directory.  This deliberately builds no Poco
# source or targets, so it catches an accidental internal-header dependency.
add_test(
    NAME "poco_public_header"
    COMMAND "${CMAKE_COMMAND}"
        "-DPOCO_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/.."
        "-DTEST_GENERATOR=${CMAKE_GENERATOR}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/verify-public-header.cmake"
)
set_tests_properties("poco_public_header" PROPERTIES TIMEOUT 60)

# Standalone Poco must not compile the legacy dummy catalog or advertise
# Animator-only APIs.  The fixture verifies both the source graph and the
# diagnostic produced when a script asks for one of those unavailable APIs.
add_test(
    NAME "poco_binding_cleanup"
    COMMAND "${CMAKE_COMMAND}"
        "-DPOCO_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/.."
        "-DPOCO_EXECUTABLE=$<TARGET_FILE:poco_cli>"
        "-DUNAVAILABLE_API_SCRIPT=${CMAKE_CURRENT_SOURCE_DIR}/neg/animator_api_unavailable.poc"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/verify-binding-cleanup.cmake"
)
set_tests_properties("poco_binding_cleanup" PROPERTIES TIMEOUT 20)

# Mixed integer/floating/null/string/pointer calls through the standalone
# registry, so the default promotions reach libffi with their native C
# representation.  The static audit of the declared result types is an
# Animator-side test (ani_poco_live_variadic_bindings).
add_poco_pos_test(live_variadic_bindings pos/live_variadic_bindings.poc)

# Nothing under poco/ may read the consumer's source tree.  This static scan
# is cheap enough to run unconditionally, unlike the full extraction gate.
add_test(
    NAME "poco_source_boundary"
    COMMAND "${CMAKE_COMMAND}"
        "-DPOCO_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/.."
        -P "${CMAKE_CURRENT_SOURCE_DIR}/verify-source-boundary.cmake"
)
set_tests_properties("poco_source_boundary" PROPERTIES TIMEOUT 30)

# GLOBAL_STATE_INVENTORY.md used to be audited by hand against a list of names,
# which could only find state someone had already noticed.  This asks the
# linker for every writable object in the core instead, so a new global fails
# on the commit that adds it.
#
# At -O1 and above the AArch64 backend pools every internal global into one
# anonymous "MergedGlobals" object, which erases exactly the names the audit
# reads.  The flag is attached here rather than in poco/CMakeLists.txt so the
# test that needs it owns it: a consumer building with POCO_BUILD_TESTS=OFF
# gets the stock codegen.  The verifier still fails loudly on a MergedGlobals
# symbol, so a build that drops the flag reports a broken audit rather than a
# clean one.
# Probed by compiler id rather than by check_c_compiler_flag: that runs a
# try_compile, and a nested configure of this tree (the extraction-boundary
# sandbox) does not always have a usable C toolchain at that point.  Clang
# accepts -mno-global-merge on every target and ignores it where the pass does
# not run, so the plain guard is enough.
if(CMAKE_C_COMPILER_ID MATCHES "Clang")
    target_compile_options(poco_core PRIVATE -mno-global-merge)
endif()

# The audit reads section names with nm or objdump, which a Windows build
# does not have; the source it audits is the same everywhere.
if(NOT WIN32)
    add_test(
        NAME "poco_global_state_inventory"
        COMMAND "${CMAKE_COMMAND}"
            "-DPOCO_CORE_LIBRARY=$<TARGET_FILE:poco_core>"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/verify-global-state.cmake"
    )
    set_tests_properties("poco_global_state_inventory" PROPERTIES TIMEOUT 30)
endif()

# The String experiment is compiled by no other configuration, so without this
# it goes back to rotting the moment someone edits the code around it.
add_test(
    NAME "poco_string_experiment_compiles"
    COMMAND "${CMAKE_COMMAND}"
        "-DPOCO_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/.."
        "-DPOCO_BUILD_DIR=${CMAKE_CURRENT_BINARY_DIR}/string-experiment-build"
        "-DTEST_GENERATOR=${CMAKE_GENERATOR}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/verify-string-experiment-build.cmake"
)
set_tests_properties("poco_string_experiment_compiles" PROPERTIES TIMEOUT 600)

# Extraction gate: the copied standalone tree configures, builds, installs,
# and runs its own tests, then verifies source and package consumers.  It is
# intentionally opt-in because that full independent build is expensive.
if(POCO_ENABLE_EXTRACTION_BOUNDARY_TEST)
    add_test(
        NAME "poco_extraction_boundary"
        COMMAND "${CMAKE_COMMAND}"
            "-DPOCO_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/.."
            "-DTEST_GENERATOR=${CMAKE_GENERATOR}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/verify-extraction-boundary.cmake"
    )
    # The gate runs two nested CMake builds and a whole CTest suite of its own.
    # Sharing a machine with seven other tests made it miss its old 300s budget
    # and, once, fail an inner test outright, so it gets the host to itself and
    # a budget that survives a cold build.
    set_tests_properties("poco_extraction_boundary" PROPERTIES
        TIMEOUT 900
        RUN_SERIAL TRUE
        PROCESSORS 4
    )
endif()

# This is deliberately separate from the copied-tree gate: it confirms the
# current Animator-integrated target still runs a simple Poco script.
add_test(
    NAME "poco_animator_integration_control"
    COMMAND "${CMAKE_COMMAND}"
        "-DPOCO_EXECUTABLE=$<TARGET_FILE:poco_cli>"
        "-DPOCO_SCRIPT=${CMAKE_CURRENT_SOURCE_DIR}/hello.poc"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/verify-animator-integration.cmake"
)
set_tests_properties("poco_animator_integration_control" PROPERTIES TIMEOUT 30)

# The generic hello module test is registered in
# poco/examples/hello/CMakeLists.txt as "poco_generic_hello".  It remains
# distinct from this directory's historical hello script smoke test.

# Add more general tests as needed:
# add_poco_test(atof "ATOF.POC")
# add_poco_test(comma "COMMA.POC")
# add_poco_test(float "FLOAT.POC")
# add_poco_test(forever "FOREVER.POC")
# add_poco_test(if "IF.POC")
# add_poco_test(short "SHORT.POC")
# add_poco_test(struct "STRUCT.POC")
# etc...
