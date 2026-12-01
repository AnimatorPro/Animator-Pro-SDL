# Host-independent unit tests: the module's sources linked into a minunit
# executable and driven through its descriptor with a fake host, plus the
# parsers on fixtures the tests write under the build tree.
add_executable(objpaint_unit
    test_objpaint.c
    test_obj.c
    test_image.c
    test_quant.c
    test_frames.c
    test_view.c
    test_export.c
    test_raster.c
    test_camera.c
    test_paint.c
    ../op_module.c
    ../op_file.c
    ../op_text.c
    ../op_obj.c
    ../op_mtl.c
    ../op_island.c
    ../op_image.c
    ../op_stb.c
    ../op_texture.c
    ../op_view.c
    ../op_export.c
    ../op_raster.c
    ../op_camera.c
    ../op_paint.c
)
# As the module: the rasterizer goldens hold on every target.
if(MSVC)
    target_compile_options(objpaint_unit PRIVATE /fp:precise)
else()
    target_compile_options(objpaint_unit PRIVATE -ffp-contract=off)
endif()
if(NOT MSVC)
    set_source_files_properties(../op_stb.c PROPERTIES COMPILE_OPTIONS "-fwrapv")
    # test_image.c compiles stb_image_write for its fixtures; its JPEG bit
    # writer shifts a signed int past the top bit.  Third-party, test-only:
    # keep a sanitized build quiet about it rather than patch thirdparty/.
    set_source_files_properties(test_image.c PROPERTIES
        COMPILE_OPTIONS "-fno-sanitize=shift")
endif()
target_include_directories(objpaint_unit PRIVATE
    "${CMAKE_SOURCE_DIR}/thirdparty/minunit"
    "${CMAKE_SOURCE_DIR}/thirdparty/stb"
    "${CMAKE_SOURCE_DIR}/src/inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/.."
)
target_compile_definitions(objpaint_unit PRIVATE
    OBJPAINT_TEST_DIR="${CMAKE_CURRENT_BINARY_DIR}/objpaint_test_files"
    OBJPAINT_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/golden"
)
target_link_libraries(objpaint_unit PRIVATE Poco::poco gfxlib raster trdutil)
if(UNIX)
    target_link_libraries(objpaint_unit PRIVATE m)
endif()
add_test(NAME objpaint_unit COMMAND objpaint_unit)
set_tests_properties(objpaint_unit PROPERTIES TIMEOUT 15)

# The built module exports its entry point and nothing else (Windows needs no
# check: see verify-exports.cmake).
if(UNIX AND CMAKE_NM)
    if(APPLE)
        set(_objpaint_nm_platform apple)
    else()
        set(_objpaint_nm_platform elf)
    endif()
    add_test(
        NAME objpaint_exports_only_the_entry_point
        COMMAND ${CMAKE_COMMAND}
            -DNM=${CMAKE_NM}
            -DMODULE=$<TARGET_FILE:objpaint>
            -DPLATFORM=${_objpaint_nm_platform}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/verify-exports.cmake
    )
    set_tests_properties(objpaint_exports_only_the_entry_point PROPERTIES TIMEOUT 15)
endif()
