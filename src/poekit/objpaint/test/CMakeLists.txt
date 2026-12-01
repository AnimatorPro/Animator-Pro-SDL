# Host-independent unit tests: the module's sources linked into a minunit
# executable and driven through its descriptor with a fake host.
add_executable(objpaint_unit
    test_objpaint.c
    ../op_module.c
)
target_include_directories(objpaint_unit PRIVATE
    "${CMAKE_SOURCE_DIR}/thirdparty/minunit"
    "${CMAKE_SOURCE_DIR}/src/inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/.."
)
target_link_libraries(objpaint_unit PRIVATE Poco::poco gfxlib raster)
if(UNIX)
    target_link_libraries(objpaint_unit PRIVATE m)
endif()
add_test(NAME objpaint_unit COMMAND objpaint_unit)
set_tests_properties(objpaint_unit PROPERTIES TIMEOUT 15)
