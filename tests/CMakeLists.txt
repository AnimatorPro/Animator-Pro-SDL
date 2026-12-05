
cmake_minimum_required(VERSION 3.16)
project(TestApp)

set(CMAKE_C_STANDARD 11)

# set(SDL_TEST_SOURCES
# 		sdl_test.c
# 		../src/pj_sdl/pj_sdl.c
# )

# add_executable(sdl_test "${SDL_TEST_SOURCES}")
# target_include_directories(sdl_test PUBLIC ../src/inc)
# target_link_libraries(sdl_test
# 		SDL3::SDL3-static
# 		m
# 		nfd
# 		"-framework AppKit"
# 		"-framework UniformTypeIdentifiers"
# )

# set_target_properties(
# 		sdl_test
# 	PROPERTIES
# 		MACOSX_BUNDLE YES
# 		XCODE_ATTRIBUTE_CLANG_ENABLE_OBJC_ARC YES
# 		XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER "com.vpaint.test-app"
# )

# ## pre-build required or signing will fail
# add_custom_command(
# 	TARGET sdl_test
# 	PRE_BUILD
# 		COMMAND ${CMAKE_COMMAND} -E copy_directory
# 			"${CMAKE_CURRENT_SOURCE_DIR}/resource" "$<TARGET_FILE_DIR:sdl_test>/../Resources"
# )


## ffi test (disabled; ffi_test.cc kept for reference)
# if (WITH_POCO)
# 	set(FFI_TEST_SOURCES
#             ffi_test.cc
#     )
#
# 	add_executable(ffi_test "${FFI_TEST_SOURCES}")
# 	target_link_libraries(ffi_test ffi_static)
# endif()

###############################################################################
# Minunit C unit tests for Poco library functions
# Runs only when WITH_POCO=ON (consistent with "Poco library testing" scope)
###############################################################################
if (WITH_POCO)
	# Minunit is header-only
	set(MINUNIT_INCLUDE_DIR "${CMAKE_SOURCE_DIR}/thirdparty/minunit")

	# --- files with UTF-8 names (fileio/u8file.c) ---
	add_executable(test_u8file test_u8file.c)
	target_include_directories(test_u8file PRIVATE
		${MINUNIT_INCLUDE_DIR}
		${CMAKE_SOURCE_DIR}/src/inc
	)
	target_link_libraries(test_u8file PRIVATE trdfile)
	add_test(NAME test_u8file COMMAND test_u8file)
	set_tests_properties(test_u8file PROPERTIES TIMEOUT 30)

	# --- native dialog filter tests ---
	add_executable(test_dialog_filter
		test_dialog_filter.c
		${CMAKE_SOURCE_DIR}/src/pj_sdl/dialog_filter.c
	)
	target_include_directories(test_dialog_filter PRIVATE
		${MINUNIT_INCLUDE_DIR}
		${CMAKE_SOURCE_DIR}/src/inc
	)
	add_test(NAME test_dialog_filter COMMAND test_dialog_filter)
	set_tests_properties(test_dialog_filter PROPERTIES TIMEOUT 30)

	# --- fix_suffix / pj_inc_filename tests ---
	add_executable(test_fix_suffix test_fix_suffix.c)
	target_include_directories(test_fix_suffix PRIVATE
		${MINUNIT_INCLUDE_DIR}
		${CMAKE_SOURCE_DIR}/src/inc
	)
	target_link_libraries(test_fix_suffix PRIVATE trdfile)
	add_test(NAME test_fix_suffix COMMAND test_fix_suffix)
	set_tests_properties(test_fix_suffix PROPERTIES TIMEOUT 30)

	# --- color HLS tests ---
	add_executable(test_color_hls test_color_hls.c)
	target_include_directories(test_color_hls PRIVATE
		${MINUNIT_INCLUDE_DIR}
		${CMAKE_SOURCE_DIR}/src/inc
	)
	target_link_libraries(test_color_hls PRIVATE gfxlib trdutil)
	add_test(NAME test_color_hls COMMAND test_color_hls)
	set_tests_properties(test_color_hls PROPERTIES TIMEOUT 30)

	# --- pj_trash_file tests (macOS Trash, freedesktop trash) ---
	if (NOT WIN32)
		add_executable(test_trash test_trash.c)
		target_include_directories(test_trash PRIVATE
			${MINUNIT_INCLUDE_DIR}
			${CMAKE_SOURCE_DIR}/src/inc
			${CMAKE_SOURCE_DIR}/src/pj_sdl
		)
		target_link_libraries(test_trash PRIVATE pj_sdl)
		if (APPLE)
			# sdl_mac.m also calls into SDL, and needs Foundation
			target_link_libraries(test_trash PRIVATE SDL3-static "-framework Foundation")
		endif()
		add_test(NAME test_trash COMMAND test_trash)
		set_tests_properties(test_trash PROPERTIES TIMEOUT 30)
	endif()

	# --- host services offered to generic Poco modules ---
	add_executable(test_ani_service_registry
		test_ani_service_registry.c
		${CMAKE_SOURCE_DIR}/src/ani_poco/service_registry.c
	)
	target_include_directories(test_ani_service_registry PRIVATE
		${MINUNIT_INCLUDE_DIR}
		${CMAKE_SOURCE_DIR}/src/ani_poco
	)
	add_test(NAME test_ani_service_registry COMMAND test_ani_service_registry)
	set_tests_properties(test_ani_service_registry PROPERTIES TIMEOUT 30)
endif()

###############################################################################
# Tagged bytemap raster type: plain raster-library unit tests, no fixture.
###############################################################################
if (TARGET raster AND TARGET trdutil)
	add_executable(test_tagrast test_tagrast.c)
	target_include_directories(test_tagrast PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/src/inc
	)
	target_link_libraries(test_tagrast PRIVATE raster trdutil)
	add_test(NAME test_tagrast COMMAND test_tagrast)
	set_tests_properties(test_tagrast PROPERTIES TIMEOUT 30)
endif()

###############################################################################
# Undo/redo tests.  These drive the application core headlessly through the
# vpcore static library and do not depend on WITH_POCO.
###############################################################################
if (TARGET vpcore)
	add_executable(test_undo_fixture
		test_undo_fixture.c
		undo_fixture.c
	)
	target_include_directories(test_undo_fixture PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/src/inc
		${CMAKE_SOURCE_DIR}/src
	)
	target_compile_definitions(test_undo_fixture PRIVATE CLIB_MEMORY)
	target_link_libraries(test_undo_fixture PRIVATE vpcore)
	if (WITH_POCO)
		target_link_libraries(test_undo_fixture PRIVATE ani_poco_adapter)
	endif()
	# The app finds its resources in <cwd>/resource.
	add_test(NAME test_undo_fixture COMMAND test_undo_fixture
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
	set_tests_properties(test_undo_fixture PROPERTIES TIMEOUT 60)
endif()

###############################################################################
# Golden-frame harness: capture the presented frame as RGB and compare it
# byte for byte with tests/golden/<name>.gfr (GOLDEN_UPDATE=1 rewrites).
###############################################################################
if (TARGET vpcore)
	add_executable(test_golden_frame
		test_golden_frame.c
		golden_frame.c
		undo_fixture.c
	)
	target_include_directories(test_golden_frame PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/thirdparty/stb
		${CMAKE_SOURCE_DIR}/src/inc
	)
	target_compile_definitions(test_golden_frame PRIVATE CLIB_MEMORY
		GOLDEN_DIR="${CMAKE_SOURCE_DIR}/tests/golden")
	target_link_libraries(test_golden_frame PRIVATE vpcore)
	if (WITH_POCO)
		target_link_libraries(test_golden_frame PRIVATE ani_poco_adapter)
	endif()
	add_test(NAME test_golden_frame COMMAND test_golden_frame
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
	set_tests_properties(test_golden_frame PROPERTIES TIMEOUT 60)
endif()

###############################################################################
# Presentation loop: table[class][index] on synthetic buffers, and the
# palette and golden capture on the headless core.
###############################################################################
if (TARGET vpcore)
	add_executable(test_present
		test_present.c
		golden_frame.c
		undo_fixture.c
	)
	target_include_directories(test_present PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/thirdparty/stb
		${CMAKE_SOURCE_DIR}/src/inc
	)
	target_compile_definitions(test_present PRIVATE CLIB_MEMORY
		GOLDEN_DIR="${CMAKE_SOURCE_DIR}/tests/golden")
	target_link_libraries(test_present PRIVATE vpcore)
	if (WITH_POCO)
		target_link_libraries(test_present PRIVATE ani_poco_adapter)
	endif()
	add_test(NAME test_present COMMAND test_present
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
	set_tests_properties(test_present PROPERTIES TIMEOUT 60)
endif()

###############################################################################
# The width and height panel behind Qsize (qsizemenu.c), driven by scripted
# clicks; the flic format menu beside it.
###############################################################################
if (TARGET vpcore)
	add_executable(test_qsize_menu
		test_qsize_menu.c
		script_input.c
		undo_fixture.c
	)
	target_include_directories(test_qsize_menu PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/src/inc
	)
	target_compile_definitions(test_qsize_menu PRIVATE CLIB_MEMORY)
	target_link_libraries(test_qsize_menu PRIVATE vpcore)
	if (WITH_POCO)
		target_link_libraries(test_qsize_menu PRIVATE ani_poco_adapter)
	endif()
	add_test(NAME test_qsize_menu COMMAND test_qsize_menu
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
	set_tests_properties(test_qsize_menu PROPERTIES TIMEOUT 60)
endif()

###############################################################################
# Tagged screen and window backing store, with class scopes: which class the
# window library writes, and how classes move with windows.
###############################################################################
if (TARGET vpcore)
	add_executable(test_ui_class
		test_ui_class.c
		golden_frame.c
		script_input.c
		undo_fixture.c
	)
	target_include_directories(test_ui_class PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/thirdparty/stb
		${CMAKE_SOURCE_DIR}/src/inc
	)
	target_compile_definitions(test_ui_class PRIVATE CLIB_MEMORY
		GOLDEN_DIR="${CMAKE_SOURCE_DIR}/tests/golden")
	target_link_libraries(test_ui_class PRIVATE vpcore)
	if (WITH_POCO)
		target_link_libraries(test_ui_class PRIVATE ani_poco_adapter)
	endif()
	add_test(NAME test_ui_class COMMAND test_ui_class
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
	set_tests_properties(test_ui_class PROPERTIES TIMEOUT 60)
endif()

###############################################################################
# Media Shelf: the shelf driven headless, with a folder tree of real flics
# and cels (shelf_fixture), scripted mouse and keys (script_input) and
# whole-screen goldens in tests/golden/shelf (GOLDEN_UPDATE=1 rewrites).
###############################################################################
if (TARGET vpcore)
	add_executable(test_shelf
		test_shelf.c
		golden_frame.c
		script_input.c
		shelf_fixture.c
		shelf_golden.c
		undo_fixture.c
	)
	target_include_directories(test_shelf PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/thirdparty/stb
		${CMAKE_SOURCE_DIR}/src/inc
	)
	target_compile_definitions(test_shelf PRIVATE CLIB_MEMORY
		GOLDEN_DIR="${CMAKE_SOURCE_DIR}/tests/golden"
		SHELF_GOLDEN_DIR="${CMAKE_SOURCE_DIR}/tests/golden/shelf")
	target_link_libraries(test_shelf PRIVATE vpcore)
	if (WITH_POCO)
		target_link_libraries(test_shelf PRIVATE ani_poco_adapter)
	endif()
	add_test(NAME test_shelf COMMAND test_shelf
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
	set_tests_properties(test_shelf PROPERTIES TIMEOUT 120)
endif()

# Media Shelf store: recents, pins and user folders (shelf_store.c), with the
# undo fixture's preferences directory holding the store file.
if (TARGET vpcore)
	add_executable(test_shelf_store
		test_shelf_store.c
		undo_fixture.c
	)
	target_include_directories(test_shelf_store PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/src/inc
	)
	target_compile_definitions(test_shelf_store PRIVATE CLIB_MEMORY)
	target_link_libraries(test_shelf_store PRIVATE vpcore)
	if (WITH_POCO)
		target_link_libraries(test_shelf_store PRIVATE ani_poco_adapter)
	endif()
	add_test(NAME test_shelf_store COMMAND test_shelf_store
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
	set_tests_properties(test_shelf_store PROPERTIES TIMEOUT 60)
endif()

# Media Shelf recents: flic and cel loads and saves (and Poco's SaveFlic)
# record their files; temp files are left out.
if (TARGET vpcore)
	add_executable(test_shelf_recents
		test_shelf_recents.c
		undo_fixture.c
	)
	target_include_directories(test_shelf_recents PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/src/inc
		${CMAKE_SOURCE_DIR}/src
	)
	target_compile_definitions(test_shelf_recents PRIVATE CLIB_MEMORY)
	target_link_libraries(test_shelf_recents PRIVATE vpcore)
	if (WITH_POCO)
		target_compile_definitions(test_shelf_recents PRIVATE SHELF_RECENTS_POCO)
		target_link_libraries(test_shelf_recents PRIVATE ani_poco_adapter)
	endif()
	add_test(NAME test_shelf_recents COMMAND test_shelf_recents
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
	set_tests_properties(test_shelf_recents PROPERTIES TIMEOUT 120)
endif()

if (TARGET vpcore)
	add_executable(test_undo_bugs
		test_undo_bugs.c
		undo_fixture.c
	)
	target_include_directories(test_undo_bugs PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/src/inc
	)
	target_compile_definitions(test_undo_bugs PRIVATE CLIB_MEMORY)
	target_link_libraries(test_undo_bugs PRIVATE vpcore)
	if (WITH_POCO)
		target_link_libraries(test_undo_bugs PRIVATE ani_poco_adapter)
	endif()
	add_test(NAME test_undo_bugs COMMAND test_undo_bugs
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
	set_tests_properties(test_undo_bugs PROPERTIES TIMEOUT 120)
endif()

if (TARGET vpcore)
	add_executable(test_input_events
		test_input_events.c
		undo_fixture.c
	)
	target_include_directories(test_input_events PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/src/inc
		${CMAKE_SOURCE_DIR}/src/input
		${CMAKE_SOURCE_DIR}/src/pj_sdl
	)
	target_compile_definitions(test_input_events PRIVATE CLIB_MEMORY)
	target_link_libraries(test_input_events PRIVATE vpcore)
	if (WITH_POCO)
		target_link_libraries(test_input_events PRIVATE ani_poco_adapter)
	endif()
	add_test(NAME test_input_events COMMAND test_input_events
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
	set_tests_properties(test_input_events PROPERTIES TIMEOUT 60)
endif()

if (TARGET vpcore)
	add_executable(test_undo_stack
		test_undo_stack.c
		undo_fixture.c
	)
	target_include_directories(test_undo_stack PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/src/inc
		${CMAKE_SOURCE_DIR}/src
	)
	target_compile_definitions(test_undo_stack PRIVATE CLIB_MEMORY)
	target_link_libraries(test_undo_stack PRIVATE vpcore)
	if (WITH_POCO)
		target_link_libraries(test_undo_stack PRIVATE ani_poco_adapter)
	endif()
	add_test(NAME test_undo_stack COMMAND test_undo_stack
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
	set_tests_properties(test_undo_stack PROPERTIES TIMEOUT 120)
endif()

if (TARGET vpcore)
	add_executable(test_undo_hooks
		test_undo_hooks.c
		undo_fixture.c
	)
	target_include_directories(test_undo_hooks PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/src/inc
		${CMAKE_SOURCE_DIR}/src
	)
	target_compile_definitions(test_undo_hooks PRIVATE CLIB_MEMORY)
	target_link_libraries(test_undo_hooks PRIVATE vpcore)
	if (WITH_POCO)
		target_link_libraries(test_undo_hooks PRIVATE ani_poco_adapter)
	endif()
	add_test(NAME test_undo_hooks COMMAND test_undo_hooks
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
	set_tests_properties(test_undo_hooks PROPERTIES TIMEOUT 120)
endif()

if (TARGET vpcore)
	add_executable(test_undo_flic
		test_undo_flic.c
		undo_fixture.c
	)
	target_include_directories(test_undo_flic PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/src/inc
		${CMAKE_SOURCE_DIR}/src
	)
	target_compile_definitions(test_undo_flic PRIVATE CLIB_MEMORY)
	target_link_libraries(test_undo_flic PRIVATE vpcore)
	if (WITH_POCO)
		target_link_libraries(test_undo_flic PRIVATE ani_poco_adapter)
	endif()
	add_test(NAME test_undo_flic COMMAND test_undo_flic
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
	set_tests_properties(test_undo_flic PROPERTIES TIMEOUT 120)
endif()

if (TARGET vpcore)
	add_executable(test_undo_cel
		test_undo_cel.c
		undo_fixture.c
	)
	target_include_directories(test_undo_cel PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/src/inc
		${CMAKE_SOURCE_DIR}/src
	)
	target_compile_definitions(test_undo_cel PRIVATE CLIB_MEMORY)
	target_link_libraries(test_undo_cel PRIVATE vpcore)
	if (WITH_POCO)
		target_link_libraries(test_undo_cel PRIVATE ani_poco_adapter)
	endif()
	add_test(NAME test_undo_cel COMMAND test_undo_cel
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
	set_tests_properties(test_undo_cel PROPERTIES TIMEOUT 120)
endif()

if (TARGET vpcore)
	add_executable(test_undo_new_ops
		test_undo_new_ops.c
		undo_fixture.c
	)
	target_include_directories(test_undo_new_ops PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/src/inc
		${CMAKE_SOURCE_DIR}/src
	)
	target_compile_definitions(test_undo_new_ops PRIVATE CLIB_MEMORY)
	target_link_libraries(test_undo_new_ops PRIVATE vpcore)
	if (WITH_POCO)
		target_link_libraries(test_undo_new_ops PRIVATE ani_poco_adapter)
	endif()
	add_test(NAME test_undo_new_ops COMMAND test_undo_new_ops
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
	set_tests_properties(test_undo_new_ops PROPERTIES TIMEOUT 120)
endif()

if (TARGET vpcore)
	add_executable(test_undo_frames
		test_undo_frames.c
		undo_fixture.c
	)
	target_include_directories(test_undo_frames PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/src/inc
		${CMAKE_SOURCE_DIR}/src
	)
	target_compile_definitions(test_undo_frames PRIVATE CLIB_MEMORY)
	target_link_libraries(test_undo_frames PRIVATE vpcore)
	if (WITH_POCO)
		target_link_libraries(test_undo_frames PRIVATE ani_poco_adapter)
	endif()
	add_test(NAME test_undo_frames COMMAND test_undo_frames
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
	set_tests_properties(test_undo_frames PROPERTIES TIMEOUT 120)
endif()

if (TARGET vpcore)
	add_executable(test_undo_screen_mask
		test_undo_screen_mask.c
		undo_fixture.c
	)
	target_include_directories(test_undo_screen_mask PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/src/inc
		${CMAKE_SOURCE_DIR}/src
	)
	target_compile_definitions(test_undo_screen_mask PRIVATE CLIB_MEMORY)
	target_link_libraries(test_undo_screen_mask PRIVATE vpcore)
	if (WITH_POCO)
		target_link_libraries(test_undo_screen_mask PRIVATE ani_poco_adapter)
	endif()
	add_test(NAME test_undo_screen_mask COMMAND test_undo_screen_mask
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
	set_tests_properties(test_undo_screen_mask PROPERTIES TIMEOUT 120)
endif()

if (TARGET vpcore)
	add_executable(test_undo_range
		test_undo_range.c
		undo_fixture.c
	)
	target_include_directories(test_undo_range PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/src/inc
		${CMAKE_SOURCE_DIR}/src
	)
	target_compile_definitions(test_undo_range PRIVATE CLIB_MEMORY)
	target_link_libraries(test_undo_range PRIVATE vpcore)
	if (WITH_POCO)
		target_link_libraries(test_undo_range PRIVATE ani_poco_adapter)
	endif()
	add_test(NAME test_undo_range COMMAND test_undo_range
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
	set_tests_properties(test_undo_range PROPERTIES TIMEOUT 120)
endif()

if (TARGET vpcore)
	add_executable(test_undo_keys
		test_undo_keys.c
		undo_fixture.c
	)
	target_include_directories(test_undo_keys PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/src/inc
		${CMAKE_SOURCE_DIR}/src
	)
	target_compile_definitions(test_undo_keys PRIVATE CLIB_MEMORY)
	target_link_libraries(test_undo_keys PRIVATE vpcore)
	if (WITH_POCO)
		target_link_libraries(test_undo_keys PRIVATE ani_poco_adapter)
	endif()
	add_test(NAME test_undo_keys COMMAND test_undo_keys
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
	set_tests_properties(test_undo_keys PROPERTIES TIMEOUT 120)
endif()

if (TARGET vpcore)
	add_executable(test_undo_direct
		test_undo_direct.c
		undo_fixture.c
	)
	target_include_directories(test_undo_direct PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/src/inc
		${CMAKE_SOURCE_DIR}/src
	)
	target_compile_definitions(test_undo_direct PRIVATE CLIB_MEMORY)
	target_link_libraries(test_undo_direct PRIVATE vpcore)
	if (WITH_POCO)
		target_link_libraries(test_undo_direct PRIVATE ani_poco_adapter)
	endif()
	add_test(NAME test_undo_direct COMMAND test_undo_direct
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
	set_tests_properties(test_undo_direct PROPERTIES TIMEOUT 120)
endif()

if (TARGET vpcore)
	add_executable(test_undo_modal
		test_undo_modal.c
		undo_fixture.c
	)
	target_include_directories(test_undo_modal PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/src/inc
		${CMAKE_SOURCE_DIR}/src
	)
	target_compile_definitions(test_undo_modal PRIVATE CLIB_MEMORY)
	target_link_libraries(test_undo_modal PRIVATE vpcore)
	if (WITH_POCO)
		target_link_libraries(test_undo_modal PRIVATE ani_poco_adapter)
	endif()
	add_test(NAME test_undo_modal COMMAND test_undo_modal
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
	set_tests_properties(test_undo_modal PROPERTIES TIMEOUT 120)
endif()

if (TARGET vpcore)
	add_executable(test_undo_aborts
		test_undo_aborts.c
		undo_fixture.c
	)
	target_include_directories(test_undo_aborts PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/src/inc
		${CMAKE_SOURCE_DIR}/src
	)
	target_compile_definitions(test_undo_aborts PRIVATE CLIB_MEMORY)
	target_link_libraries(test_undo_aborts PRIVATE vpcore)
	if (WITH_POCO)
		target_link_libraries(test_undo_aborts PRIVATE ani_poco_adapter)
	endif()
	add_test(NAME test_undo_aborts COMMAND test_undo_aborts
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
	set_tests_properties(test_undo_aborts PROPERTIES TIMEOUT 120)
endif()

if (TARGET vpcore)
	add_executable(test_undo_misc
		test_undo_misc.c
		undo_fixture.c
	)
	target_include_directories(test_undo_misc PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/src/inc
		${CMAKE_SOURCE_DIR}/src
	)
	target_compile_definitions(test_undo_misc PRIVATE CLIB_MEMORY)
	target_link_libraries(test_undo_misc PRIVATE vpcore)
	if (WITH_POCO)
		target_link_libraries(test_undo_misc PRIVATE ani_poco_adapter)
	endif()
	add_test(NAME test_undo_misc COMMAND test_undo_misc
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
	set_tests_properties(test_undo_misc PROPERTIES TIMEOUT 120)
endif()

if (TARGET vpcore)
	add_executable(test_undo_persist
		test_undo_persist.c
		undo_fixture.c
	)
	target_include_directories(test_undo_persist PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/src/inc
		${CMAKE_SOURCE_DIR}/src
	)
	target_compile_definitions(test_undo_persist PRIVATE CLIB_MEMORY)
	target_link_libraries(test_undo_persist PRIVATE vpcore)
	if (WITH_POCO)
		target_link_libraries(test_undo_persist PRIVATE ani_poco_adapter)
	endif()
	add_test(NAME test_undo_persist COMMAND test_undo_persist
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
	set_tests_properties(test_undo_persist PROPERTIES TIMEOUT 120)
endif()

if (TARGET vpcore)
	add_executable(test_undo_refuse
		test_undo_refuse.c
		undo_fixture.c
	)
	target_include_directories(test_undo_refuse PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/src/inc
		${CMAKE_SOURCE_DIR}/src
	)
	target_compile_definitions(test_undo_refuse PRIVATE CLIB_MEMORY)
	target_link_libraries(test_undo_refuse PRIVATE vpcore)
	if (WITH_POCO)
		target_link_libraries(test_undo_refuse PRIVATE ani_poco_adapter)
	endif()
	add_test(NAME test_undo_refuse COMMAND test_undo_refuse
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
	set_tests_properties(test_undo_refuse PROPERTIES TIMEOUT 120)
endif()

if (TARGET vpcore AND WITH_POCO)
	add_executable(test_undo_poco
		test_undo_poco.c
		undo_fixture.c
	)
	target_include_directories(test_undo_poco PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/src/inc
		${CMAKE_SOURCE_DIR}/src
	)
	target_compile_definitions(test_undo_poco PRIVATE CLIB_MEMORY)
	target_link_libraries(test_undo_poco PRIVATE vpcore ani_poco_adapter)
	add_test(NAME test_undo_poco COMMAND test_undo_poco
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
	set_tests_properties(test_undo_poco PROPERTIES TIMEOUT 120)
endif()

if (TARGET vpcore AND WITH_POCO)
	add_executable(test_poco_ptr_args
		test_poco_ptr_args.c
		undo_fixture.c
	)
	target_include_directories(test_poco_ptr_args PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/src/inc
		${CMAKE_SOURCE_DIR}/src
	)
	target_compile_definitions(test_poco_ptr_args PRIVATE CLIB_MEMORY)
	target_link_libraries(test_poco_ptr_args PRIVATE vpcore ani_poco_adapter)
	add_test(NAME test_poco_ptr_args COMMAND test_poco_ptr_args
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
	set_tests_properties(test_poco_ptr_args PROPERTIES TIMEOUT 120)
endif()

# Animator's script fnsplit (src/pocodos.c) against standalone Poco's.
if (TARGET vpcore AND TARGET ani_poco_adapter)
	add_executable(test_script_fnsplit test_script_fnsplit.c)
	target_include_directories(test_script_fnsplit PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/src/inc
	)
	target_compile_definitions(test_script_fnsplit PRIVATE CLIB_MEMORY)
	target_link_libraries(test_script_fnsplit PRIVATE vpcore ani_poco_adapter)
	add_test(NAME test_script_fnsplit COMMAND test_script_fnsplit)
	set_tests_properties(test_script_fnsplit PROPERTIES TIMEOUT 30)
endif()

if (TARGET vpcore)
	add_executable(test_undo_fileio
		test_undo_fileio.c
		undo_fixture.c
	)
	target_include_directories(test_undo_fileio PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/src/inc
		${CMAKE_SOURCE_DIR}/src
	)
	target_compile_definitions(test_undo_fileio PRIVATE CLIB_MEMORY)
	target_link_libraries(test_undo_fileio PRIVATE vpcore)
	if (WITH_POCO)
		target_link_libraries(test_undo_fileio PRIVATE ani_poco_adapter)
	endif()
	add_test(NAME test_undo_fileio COMMAND test_undo_fileio
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
	set_tests_properties(test_undo_fileio PROPERTIES TIMEOUT 120)
endif()

if (TARGET vpcore AND WITH_POCO)
	add_executable(test_globalvar
		test_globalvar.c
		undo_fixture.c
	)
	target_include_directories(test_globalvar PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/src/inc
		${CMAKE_SOURCE_DIR}/src
	)
	target_compile_definitions(test_globalvar PRIVATE CLIB_MEMORY)
	target_link_libraries(test_globalvar PRIVATE vpcore ani_poco_adapter)
	add_test(NAME test_globalvar COMMAND test_globalvar
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
	set_tests_properties(test_globalvar PROPERTIES TIMEOUT 60)
endif()

if (TARGET vpcore)
	add_executable(test_zoom_scale
		test_zoom_scale.c
		undo_fixture.c
	)
	target_include_directories(test_zoom_scale PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/src/inc
		${CMAKE_SOURCE_DIR}/src
	)
	target_compile_definitions(test_zoom_scale PRIVATE CLIB_MEMORY)
	target_link_libraries(test_zoom_scale PRIVATE vpcore)
	if (WITH_POCO)
		target_link_libraries(test_zoom_scale PRIVATE ani_poco_adapter)
	endif()
	add_test(NAME test_zoom_scale COMMAND test_zoom_scale
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
	set_tests_properties(test_zoom_scale PROPERTIES TIMEOUT 120)
endif()

if (TARGET vpcore)
	add_executable(test_zoom_attach
		test_zoom_attach.c
		undo_fixture.c
	)
	target_include_directories(test_zoom_attach PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/src/inc
		${CMAKE_SOURCE_DIR}/src
	)
	target_compile_definitions(test_zoom_attach PRIVATE CLIB_MEMORY)
	target_link_libraries(test_zoom_attach PRIVATE vpcore)
	if (WITH_POCO)
		target_link_libraries(test_zoom_attach PRIVATE ani_poco_adapter)
	endif()
	add_test(NAME test_zoom_attach COMMAND test_zoom_attach
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
	set_tests_properties(test_zoom_attach PROPERTIES TIMEOUT 120)
endif()

if (TARGET vpcore)
	add_executable(test_pencel_swap
		test_pencel_swap.c
		undo_fixture.c
	)
	target_include_directories(test_pencel_swap PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/src/inc
		${CMAKE_SOURCE_DIR}/src
	)
	target_compile_definitions(test_pencel_swap PRIVATE CLIB_MEMORY)
	target_link_libraries(test_pencel_swap PRIVATE vpcore)
	if (WITH_POCO)
		target_link_libraries(test_pencel_swap PRIVATE ani_poco_adapter)
	endif()
	add_test(NAME test_pencel_swap COMMAND test_pencel_swap
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
	set_tests_properties(test_pencel_swap PROPERTIES TIMEOUT 120)
endif()

###############################################################################
# Legacy Poco scripts: presented frame and read-back text against goldens
# captured before the direct-colour work (tests/golden/README.md).
###############################################################################
if (TARGET vpcore AND WITH_POCO AND TARGET colorutl)
	add_executable(test_ui_legacy_scripts
		test_ui_legacy_scripts.c
		golden_frame.c
		undo_fixture.c
	)
	target_include_directories(test_ui_legacy_scripts PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/thirdparty/stb
		${CMAKE_SOURCE_DIR}/src/inc
		${CMAKE_SOURCE_DIR}/src
	)
	target_compile_definitions(test_ui_legacy_scripts PRIVATE CLIB_MEMORY
		GOLDEN_DIR="${CMAKE_SOURCE_DIR}/tests/golden"
		LEGACY_SCRIPTS_DIR="${CMAKE_SOURCE_DIR}/tests/legacy_scripts"
		COLTEST_POC="${CMAKE_SOURCE_DIR}/src/poekit/colorutl/COLTEST.POC"
		COLORUTL_POE="$<TARGET_FILE:colorutl>")
	target_link_libraries(test_ui_legacy_scripts PRIVATE vpcore ani_poco_adapter)
	add_dependencies(test_ui_legacy_scripts colorutl)
	add_test(NAME test_ui_legacy_scripts COMMAND test_ui_legacy_scripts
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
	set_tests_properties(test_ui_legacy_scripts PROPERTIES TIMEOUT 120)
endif()

###############################################################################
# Script mode: the interactive run path keeps the activation alive for a
# session started by EnterMode(), and restarts main for ModeRestart().
###############################################################################
if (TARGET vpcore AND WITH_POCO)
	add_executable(test_smode_session
		test_smode_session.c
		undo_fixture.c
	)
	target_include_directories(test_smode_session PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/src/inc
		${CMAKE_SOURCE_DIR}/src
	)
	target_compile_definitions(test_smode_session PRIVATE CLIB_MEMORY)
	target_link_libraries(test_smode_session PRIVATE vpcore ani_poco_adapter)
	add_test(NAME test_smode_session COMMAND test_smode_session
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
	set_tests_properties(test_smode_session PROPERTIES TIMEOUT 60)
endif()

###############################################################################
# Script mode: the menu bar from the script's companion .mu, the stock panel
# with the script's buttons, and the session's key routing.
###############################################################################
if (TARGET vpcore AND WITH_POCO)
	add_executable(test_smode_menu
		test_smode_menu.c
		undo_fixture.c
	)
	target_include_directories(test_smode_menu PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/src/inc
		${CMAKE_SOURCE_DIR}/src
	)
	target_compile_definitions(test_smode_menu PRIVATE CLIB_MEMORY
		SMODE_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/smode")
	target_link_libraries(test_smode_menu PRIVATE vpcore ani_poco_adapter)
	add_test(NAME test_smode_menu COMMAND test_smode_menu
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
	set_tests_properties(test_smode_menu PROPERTIES TIMEOUT 60)
endif()

###############################################################################
# Script mode: builtins that would restructure the flic, run another program
# or open an editor are refused inside a session; the host's editors stay
# shut; frame stepping and the palette and tool requesters still work.
###############################################################################
if (TARGET vpcore AND WITH_POCO)
	add_executable(test_smode_guards
		test_smode_guards.c
		undo_fixture.c
	)
	target_include_directories(test_smode_guards PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/src/inc
		${CMAKE_SOURCE_DIR}/src
	)
	target_compile_definitions(test_smode_guards PRIVATE CLIB_MEMORY)
	target_link_libraries(test_smode_guards PRIVATE vpcore ani_poco_adapter)
	add_test(NAME test_smode_guards COMMAND test_smode_guards
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
	set_tests_properties(test_smode_guards PROPERTIES TIMEOUT 120)
endif()

###############################################################################
# Script mode: the session and live undo policies, ModeUndoStep(), and the
# undo and redo keys inside a live session.
###############################################################################
if (TARGET vpcore AND WITH_POCO)
	add_executable(test_smode_undo
		test_smode_undo.c
		undo_fixture.c
	)
	target_include_directories(test_smode_undo PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/src/inc
		${CMAKE_SOURCE_DIR}/src
	)
	target_compile_definitions(test_smode_undo PRIVATE CLIB_MEMORY)
	target_link_libraries(test_smode_undo PRIVATE vpcore ani_poco_adapter)
	add_test(NAME test_smode_undo COMMAND test_smode_undo
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
	set_tests_properties(test_smode_undo PROPERTIES TIMEOUT 120)
endif()

###############################################################################
# Script mode: modedemo end to end, and the one test that replays a recorded
# macro through the session's real menu loop.
###############################################################################
if (TARGET vpcore AND WITH_POCO)
	add_executable(test_smode_fullloop
		test_smode_fullloop.c
		golden_frame.c
		undo_fixture.c
	)
	target_include_directories(test_smode_fullloop PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/thirdparty/stb
		${CMAKE_SOURCE_DIR}/src/inc
		${CMAKE_SOURCE_DIR}/src
	)
	target_compile_definitions(test_smode_fullloop PRIVATE CLIB_MEMORY
		MODEDEMO_DIR="${CMAKE_SOURCE_DIR}/src/resource")
	target_link_libraries(test_smode_fullloop PRIVATE vpcore ani_poco_adapter)
	add_test(NAME test_smode_fullloop COMMAND test_smode_fullloop
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
	set_tests_properties(test_smode_fullloop PROPERTIES TIMEOUT 120)
endif()

###############################################################################
# Script mode: views.  The texture view covers the screen below the menus,
# shows the pencel through the zoom machinery and runs the pen tool or
# mode_click on a pen-down; the session closes it and gives the zoom back.
###############################################################################
if (TARGET vpcore AND WITH_POCO)
	add_executable(test_smode_view
		test_smode_view.c
		golden_frame.c
		undo_fixture.c
	)
	target_include_directories(test_smode_view PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/thirdparty/stb
		${CMAKE_SOURCE_DIR}/src/inc
		${CMAKE_SOURCE_DIR}/src
	)
	target_compile_definitions(test_smode_view PRIVATE CLIB_MEMORY
		MODEDEMO_DIR="${CMAKE_SOURCE_DIR}/src/resource")
	target_link_libraries(test_smode_view PRIVATE vpcore ani_poco_adapter)
	# objpaint.poe on the view service: the test copies the built module
	# beside its fixture script.
	if (TARGET objpaint)
		target_compile_definitions(test_smode_view PRIVATE
			OBJPAINT_POE="$<TARGET_FILE:objpaint>")
		add_dependencies(test_smode_view objpaint)
	endif()
	add_test(NAME test_smode_view COMMAND test_smode_view
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
	set_tests_properties(test_smode_view PROPERTIES TIMEOUT 120)
endif()

###############################################################################
# Painting in a script mode's proxy view (design 4.12.3): the pencel swap,
# the stroke hooks in tti_input and the bake, against a fake ops table.
###############################################################################
if (TARGET vpcore AND WITH_POCO)
	add_executable(test_smode_paint
		test_smode_paint.c
		undo_fixture.c
	)
	target_include_directories(test_smode_paint PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/src/inc
		${CMAKE_SOURCE_DIR}/src
	)
	target_compile_definitions(test_smode_paint PRIVATE CLIB_MEMORY)
	target_link_libraries(test_smode_paint PRIVATE vpcore ani_poco_adapter)
	add_test(NAME test_smode_paint COMMAND test_smode_paint
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
	set_tests_properties(test_smode_paint PROPERTIES TIMEOUT 120)
endif()

###############################################################################
# objpaint.poe: objpaint_smoke.poc turns a fixture model's two textures into
# the flic's frames in the headless fixture, before any session.
###############################################################################
if (TARGET vpcore AND WITH_POCO AND TARGET objpaint)
	add_executable(test_objpaint_smoke
		test_objpaint_smoke.c
		undo_fixture.c
	)
	target_include_directories(test_objpaint_smoke PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/src/inc
		${CMAKE_SOURCE_DIR}/src
		${CMAKE_SOURCE_DIR}/src/poekit/objpaint/test
	)
	target_compile_definitions(test_objpaint_smoke PRIVATE CLIB_MEMORY
		OBJPAINT_POE="$<TARGET_FILE:objpaint>"
		OBJPAINT_SMOKE_POC="${CMAKE_SOURCE_DIR}/src/poekit/objpaint/test/objpaint_smoke.poc")
	target_link_libraries(test_objpaint_smoke PRIVATE vpcore ani_poco_adapter)
	add_dependencies(test_objpaint_smoke objpaint)
	add_test(NAME poco_objpaint_smoke COMMAND test_objpaint_smoke
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
	set_tests_properties(poco_objpaint_smoke PROPERTIES TIMEOUT 120)
endif()

###############################################################################
# objpaint.poe: objpaint/export.poc writes a fixture model's frames as texture
# files through the host's picture drivers and rewrites the MTL.
###############################################################################
if (TARGET vpcore AND WITH_POCO AND TARGET objpaint)
	add_executable(test_objpaint_export
		test_objpaint_export.c
		undo_fixture.c
	)
	target_include_directories(test_objpaint_export PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/src/inc
		${CMAKE_SOURCE_DIR}/src
		${CMAKE_SOURCE_DIR}/src/poekit/objpaint/test
	)
	target_compile_definitions(test_objpaint_export PRIVATE CLIB_MEMORY
		OBJPAINT_POE="$<TARGET_FILE:objpaint>"
		OBJPAINT_EXPORT_POC="${CMAKE_SOURCE_DIR}/src/resource/objpaint/export.poc"
		OBJPAINT_EXPORT_RUN_POC="${CMAKE_SOURCE_DIR}/src/poekit/objpaint/test/objpaint_export_run.poc"
		RESOURCE_SRC_DIR="${CMAKE_SOURCE_DIR}/src/resource")
	target_link_libraries(test_objpaint_export PRIVATE vpcore ani_poco_adapter miniz)
	add_dependencies(test_objpaint_export objpaint)
	add_test(NAME poco_objpaint_export COMMAND test_objpaint_export
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
	set_tests_properties(poco_objpaint_export PROPERTIES TIMEOUT 120)
	# The same run under macOS's leak checker: the picture writers it drives
	# (GIF's colour map) must leave nothing allocated.
	if (APPLE)
		find_program(MACOS_LEAKS leaks)
		if (MACOS_LEAKS)
			add_test(NAME poco_objpaint_export_leaks
				COMMAND ${MACOS_LEAKS} --atExit -- $<TARGET_FILE:test_objpaint_export>
				WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
			set_tests_properties(poco_objpaint_export_leaks PROPERTIES TIMEOUT 300)
		endif()
	endif()
endif()

###############################################################################
# Script modes: the true-colour view layer in the presentation loop.
###############################################################################
if (TARGET vpcore AND WITH_POCO)
	add_executable(test_smode_direct
		test_smode_direct.c
		undo_fixture.c
	)
	target_include_directories(test_smode_direct PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/src/inc
		${CMAKE_SOURCE_DIR}/src
	)
	target_compile_definitions(test_smode_direct PRIVATE CLIB_MEMORY)
	target_link_libraries(test_smode_direct PRIVATE vpcore ani_poco_adapter)
	add_test(NAME test_smode_direct COMMAND test_smode_direct
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
	set_tests_properties(test_smode_direct PROPERTIES TIMEOUT 120)
endif()

###############################################################################
# objpaint.poc, the OBJ painter, with the real objpaint.poe: loading the
# fixture model into frames, the crop warning, the saved state and resume,
# the Model, View and Texture menus, a stroke through the view exported.
###############################################################################
if (TARGET vpcore AND WITH_POCO AND TARGET objpaint)
	add_executable(test_objpaint_2d
		test_objpaint_2d.c
		golden_frame.c
		undo_fixture.c
	)
	target_include_directories(test_objpaint_2d PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/thirdparty/stb
		${CMAKE_SOURCE_DIR}/src/inc
		${CMAKE_SOURCE_DIR}/src
		${CMAKE_SOURCE_DIR}/src/poekit/objpaint/test
	)
	target_compile_definitions(test_objpaint_2d PRIVATE CLIB_MEMORY
		OBJPAINT_POE="$<TARGET_FILE:objpaint>"
		OBJPAINT_POC="${CMAKE_SOURCE_DIR}/src/resource/objpaint.poc"
		OBJPAINT_MU="${CMAKE_SOURCE_DIR}/src/resource/objpaint.mu"
		OBJPAINT_EXPORT_POC="${CMAKE_SOURCE_DIR}/src/resource/objpaint/export.poc"
		OBJPAINT_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/objpaint")
	target_link_libraries(test_objpaint_2d PRIVATE vpcore ani_poco_adapter miniz)
	add_dependencies(test_objpaint_2d objpaint)
	add_test(NAME poco_objpaint_2d COMMAND test_objpaint_2d
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
	set_tests_properties(poco_objpaint_2d PROPERTIES TIMEOUT 120)
endif()

###############################################################################
# objpaint.poe in the proxy view: the rasterized model in the proxy and split
# layouts, the divider, the live refresh and layout switches; objpaint.poc's
# View and Part menus, navigation keys and drags, and resume.
###############################################################################
if (TARGET vpcore AND WITH_POCO AND TARGET objpaint)
	add_executable(test_objpaint_3d
		test_objpaint_3d.c
		golden_frame.c
		undo_fixture.c
	)
	target_include_directories(test_objpaint_3d PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/thirdparty/stb
		${CMAKE_SOURCE_DIR}/src/inc
		${CMAKE_SOURCE_DIR}/src
	)
	target_compile_definitions(test_objpaint_3d PRIVATE CLIB_MEMORY
		OBJPAINT_POE="$<TARGET_FILE:objpaint>"
		OBJPAINT_POC="${CMAKE_SOURCE_DIR}/src/resource/objpaint.poc"
		OBJPAINT_MU="${CMAKE_SOURCE_DIR}/src/resource/objpaint.mu"
		OBJPAINT_EXPORT_POC="${CMAKE_SOURCE_DIR}/src/resource/objpaint/export.poc"
		OBJPAINT_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/objpaint")
	target_link_libraries(test_objpaint_3d PRIVATE vpcore ani_poco_adapter)
	add_dependencies(test_objpaint_3d objpaint)
	add_test(NAME poco_objpaint_3d COMMAND test_objpaint_3d
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
	set_tests_properties(poco_objpaint_3d PROPERTIES TIMEOUT 120)
endif()

###############################################################################
# 3D painting end to end with the real objpaint.poe: pen tools through the
# session's menu loop on a cube under a fixed camera, the bake, undo, the
# texel-size brush, colour pick, ink refusals; objpaint.poc's 3D view.
###############################################################################
if (TARGET vpcore AND WITH_POCO AND TARGET objpaint)
	add_executable(test_objpaint_paint
		test_objpaint_paint.c
		golden_frame.c
		undo_fixture.c
	)
	target_include_directories(test_objpaint_paint PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/thirdparty/stb
		${CMAKE_SOURCE_DIR}/src/inc
		${CMAKE_SOURCE_DIR}/src
	)
	target_compile_definitions(test_objpaint_paint PRIVATE CLIB_MEMORY
		OBJPAINT_POE="$<TARGET_FILE:objpaint>"
		OBJPAINT_POC="${CMAKE_SOURCE_DIR}/src/resource/objpaint.poc"
		OBJPAINT_MU="${CMAKE_SOURCE_DIR}/src/resource/objpaint.mu"
		OBJPAINT_EXPORT_POC="${CMAKE_SOURCE_DIR}/src/resource/objpaint/export.poc"
		OBJPAINT_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/objpaint")
	target_link_libraries(test_objpaint_paint PRIVATE vpcore ani_poco_adapter miniz)
	add_dependencies(test_objpaint_paint objpaint)
	add_test(NAME poco_objpaint_paint COMMAND test_objpaint_paint
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
	set_tests_properties(poco_objpaint_paint PROPERTIES TIMEOUT 120)
endif()

###############################################################################
# The real ani's command line: -poc runs the named script, an unknown switch
# is refused.
###############################################################################
if (TARGET ani AND WITH_POCO)
	add_executable(test_cli_poc test_cli_poc.c)
	target_include_directories(test_cli_poc PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
	)
	target_compile_definitions(test_cli_poc PRIVATE
		ANI_EXE="$<TARGET_FILE:ani>"
		ANI_SRC_DIR="${CMAKE_SOURCE_DIR}/src"
		CLI_POC_DIR="${CMAKE_CURRENT_BINARY_DIR}/cli_poc")
	target_link_libraries(test_cli_poc PRIVATE SDL3-static)
	add_dependencies(test_cli_poc ani)
	add_test(NAME cli_poc COMMAND test_cli_poc
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
	set_tests_properties(cli_poc PROPERTIES TIMEOUT 180)
endif()

# Media Shelf model: listing folders and the shelf's own path functions.
if (TARGET vpcore)
	add_executable(test_shelf_list
		test_shelf_list.c
		shelf_fixture.c
		undo_fixture.c
	)
	target_include_directories(test_shelf_list PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/src/inc
	)
	target_compile_definitions(test_shelf_list PRIVATE CLIB_MEMORY)
	target_link_libraries(test_shelf_list PRIVATE vpcore)
	if (WITH_POCO)
		target_link_libraries(test_shelf_list PRIVATE ani_poco_adapter)
	endif()
	add_test(NAME test_shelf_list COMMAND test_shelf_list
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
	set_tests_properties(test_shelf_list PROPERTIES TIMEOUT 60)
endif()

# Media Shelf rules: sort, FIND filter, tile labels and PLACES path lines.
if (TARGET vpcore)
	add_executable(test_shelf_rules
		test_shelf_rules.c
		undo_fixture.c
	)
	target_include_directories(test_shelf_rules PRIVATE
		${CMAKE_SOURCE_DIR}/thirdparty/minunit
		${CMAKE_SOURCE_DIR}/src/inc
	)
	target_compile_definitions(test_shelf_rules PRIVATE CLIB_MEMORY)
	target_link_libraries(test_shelf_rules PRIVATE vpcore)
	if (WITH_POCO)
		target_link_libraries(test_shelf_rules PRIVATE ani_poco_adapter)
	endif()
	add_test(NAME test_shelf_rules COMMAND test_shelf_rules
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src)
	set_tests_properties(test_shelf_rules PROPERTIES TIMEOUT 60)
endif()

# The old browse screen is gone; nothing under src/ may name its symbols.
add_test(NAME no_reference_to_removed_browser_symbols
	COMMAND ${CMAKE_COMMAND} -DSRC_DIR=${CMAKE_SOURCE_DIR}/src
		-P ${CMAKE_CURRENT_SOURCE_DIR}/no_removed_browser_symbols.cmake)

# The C path splitter family (fnsplit, split_path, _fp_parse_dir, ...) is
# gone; script fnsplit goes through Poco's own split.
add_test(NAME no_c_path_splitter_left
	COMMAND ${CMAKE_COMMAND} -DSRC_DIR=${CMAKE_SOURCE_DIR}/src
		-P ${CMAKE_CURRENT_SOURCE_DIR}/no_c_path_splitter.cmake)
