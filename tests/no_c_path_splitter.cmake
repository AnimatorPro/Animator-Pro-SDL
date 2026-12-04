# Fails if any C source under SRC_DIR still names the deleted C path splitter
# family or its DOS length constants.  Poco scripts (src/resource) may call
# fnsplit, and the script binding's name string ("ErrCode fnsplit(...)") and
# its po_fnsplit wrapper are not C splitters, so string contents, comment
# lines and src/resource are left out of the fnsplit/fnmerge search.
#   cmake -DSRC_DIR=<src> -P no_c_path_splitter.cmake

if (NOT SRC_DIR)
	message(FATAL_ERROR "SRC_DIR not set")
endif()

set(removed
	split_path _fp_parse_dir _fp_parse_device dice_file_name
	MAX_DIR_LEN MAX_FILE_NAME_LEN MAX_SUFFIX_NAME_LEN)
list(JOIN removed "|" alternation)

file(GLOB_RECURSE sources
	"${SRC_DIR}/*.c" "${SRC_DIR}/*.h" "${SRC_DIR}/*.cpp")

set(found "")
foreach (f IN LISTS sources)
	file(RELATIVE_PATH rel "${SRC_DIR}" "${f}")
	if (rel MATCHES "^resource/")
		continue()
	endif()
	file(STRINGS "${f}" lines)
	foreach (line IN LISTS lines)
		if (line MATCHES "^[ \t]*(\\*|/\\*|//|#)")
			continue()
		endif()
		string(REGEX REPLACE "\"[^\"]*\"" "\"\"" code "${line}")
		if (code MATCHES "(^|[^A-Za-z0-9_])(${alternation})([^A-Za-z0-9_]|$)"
			OR code MATCHES "(^|[^A-Za-z0-9_])(fnsplit|fnmerge)[ \t]*\\(")
			string(APPEND found "\n  ${rel}: ${line}")
		endif()
	endforeach()
endforeach()

if (found)
	message(FATAL_ERROR "C path splitter still referenced:${found}")
endif()
message(STATUS "no C path splitter in ${SRC_DIR}")
