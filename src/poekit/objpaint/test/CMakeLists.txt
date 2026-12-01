# Host-independent unit tests: the module's sources linked into a minunit
# executable and driven through its descriptor with a fake host, plus the
# parsers on fixtures the tests write under the build tree.
add_executable(objpaint_unit
    test_objpaint.c
    test_obj.c
    ../op_module.c
    ../op_file.c
    ../op_text.c
    ../op_obj.c
    ../op_mtl.c
    ../op_island.c
)
target_include_directories(objpaint_unit PRIVATE
    "${CMAKE_SOURCE_DIR}/thirdparty/minunit"
    "${CMAKE_SOURCE_DIR}/src/inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/.."
)
target_compile_definitions(objpaint_unit PRIVATE
    OBJPAINT_TEST_DIR="${CMAKE_CURRENT_BINARY_DIR}/objpaint_test_files"
)
target_link_libraries(objpaint_unit PRIVATE Poco::poco gfxlib raster)
if(UNIX)
    target_link_libraries(objpaint_unit PRIVATE m)
endif()
add_test(NAME objpaint_unit COMMAND objpaint_unit)
set_tests_properties(objpaint_unit PROPERTIES TIMEOUT 15)
