# Run a script in the headless Animator runtime.  It must exit 0 (a script
# whose main() returns non-zero fails the harness), must not crash, and, when
# EXPECT is given, must print text matching that regular expression.
#
# Inputs: HARNESS (ani_poco_registration executable), SCRIPT (the .poc file),
# EXPECT (optional regular expression for stdout and stderr together).

if(NOT DEFINED HARNESS OR NOT DEFINED SCRIPT)
	message(FATAL_ERROR "HARNESS and SCRIPT are required")
endif()

execute_process(
	COMMAND "${HARNESS}" "${SCRIPT}"
	RESULT_VARIABLE result
	OUTPUT_VARIABLE stdout
	ERROR_VARIABLE stderr)

if(NOT result STREQUAL "0")
	message(FATAL_ERROR
		"script failed (result '${result}').\n"
		"stdout:\n${stdout}\nstderr:\n${stderr}")
endif()

if(DEFINED EXPECT AND NOT "${stderr}${stdout}" MATCHES "${EXPECT}")
	message(FATAL_ERROR
		"expected output matching '${EXPECT}'.\n"
		"stdout:\n${stdout}\nstderr:\n${stderr}")
endif()

message(STATUS "script ran headless and passed")
