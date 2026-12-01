cmake_minimum_required(VERSION 3.25 FATAL_ERROR)

# The first Animator-native module on the generic descriptor ABI: no
# LEGACY_POE, so it reaches Animator only through the host services it asks
# for by name (the script mode's "ani.mode.view").
include("${CMAKE_SOURCE_DIR}/src/ani_poco/AniPocoPoeLibrary.cmake")

ani_add_poe_library(objpaint
    SOURCES op_module.c op_file.c op_text.c op_obj.c op_mtl.c op_island.c
        op_image.c op_stb.c op_texture.c op_view.c op_export.c op_raster.c op_camera.c
        op_paint.c
)
# The rasterizer's output must be the same on every target (its goldens are
# compared byte for byte): no fused multiply-add, IEEE semantics.
if(MSVC)
    target_compile_options(objpaint PRIVATE /fp:precise)
else()
    target_compile_options(objpaint PRIVATE -ffp-contract=off)
endif()
# stb_image's JPEG IDCT can overflow int on corrupt data; make that wrap, as
# it does under MSVC, rather than leave it undefined.
if(NOT MSVC)
    set_source_files_properties(op_stb.c PROPERTIES COMPILE_OPTIONS "-fwrapv")
endif()
# Only poco_module_get (POCO_MODULE_EXPORT) leaves the module: its own
# sources are compiled hidden, and the linker keeps the symbols of the static
# gfxlib and raster it links (pj_*) inside it.  A Windows DLL exports only
# what is marked __declspec(dllexport), which is poco_module_get alone.
set_target_properties(objpaint PROPERTIES
    C_VISIBILITY_PRESET hidden
)
if(APPLE)
    target_link_options(objpaint PRIVATE "LINKER:-exported_symbol,_poco_module_get")
elseif(UNIX)
    target_link_options(objpaint PRIVATE "LINKER:--exclude-libs,ALL")
endif()

# The module through Animator's registered Poco adapter, headless: it loads
# through the descriptor ABI, reads a pixel of a Screen argument and, with no
# session open, registers nothing with the view service.
install(TARGETS objpaint DESTINATION ${CMAKE_INSTALL_PREFIX}/tests)
install(FILES OBJTEST.POC DESTINATION ${CMAKE_INSTALL_PREFIX}/tests)
if(TARGET ani_poco_registration)
    add_dependencies(ani_poco_registration objpaint)
    add_test(
        NAME poco_objpaint_load
        COMMAND $<TARGET_FILE:ani_poco_registration>
            ${CMAKE_INSTALL_PREFIX}/tests/OBJTEST.POC
        WORKING_DIRECTORY ${CMAKE_INSTALL_PREFIX}
    )
    set_tests_properties(poco_objpaint_load PROPERTIES
        TIMEOUT 15
    )
endif()

add_subdirectory(test)
