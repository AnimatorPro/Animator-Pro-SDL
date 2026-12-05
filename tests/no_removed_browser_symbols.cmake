# Fails if any source under SRC_DIR still names a symbol of the old browse
# screen, which the Media Shelf replaced.
#   cmake -DSRC_DIR=<src> -P no_removed_browser_symbols.cmake

if (NOT SRC_DIR)
	message(FATAL_ERROR "SRC_DIR not set")
endif()

set(removed
	browse_anims make_browse_cmap split_copy_path format_browse_menu
	init_bscroller show_fli_info draw_1_browse feel_1_browse bro_smblist
	brw_panel alloc_dev_sels cleanup_dev_sels black_pathlabel
	browse_panel browse_info browse_cel_info bro_menu bro_view bro_info)
list(JOIN removed "|" alternation)

file(GLOB_RECURSE sources
	"${SRC_DIR}/*.c" "${SRC_DIR}/*.h" "${SRC_DIR}/*.cpp" "${SRC_DIR}/*.mu"
	"${SRC_DIR}/*.poc" "${SRC_DIR}/*.txt")

set(found "")
foreach (f IN LISTS sources)
	file(STRINGS "${f}" hits REGEX "(^|[^A-Za-z0-9_])(${alternation})([^A-Za-z0-9_]|$)")
	foreach (h IN LISTS hits)
		file(RELATIVE_PATH rel "${SRC_DIR}" "${f}")
		string(APPEND found "\n  ${rel}: ${h}")
	endforeach()
endforeach()

if (found)
	message(FATAL_ERROR "old browser symbols still referenced:${found}")
endif()
message(STATUS "no old browser symbols in ${SRC_DIR}")
