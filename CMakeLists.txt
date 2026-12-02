cmake_minimum_required(VERSION 3.25 FATAL_ERROR)

project(animator-pro)

cmake_policy(SET CMP0114 NEW)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Enable testing
enable_testing()

if(APPLE)
	enable_language(OBJC)
	add_compile_definitions(-DSDL_PLATFORM_APPLE=1)
endif()

# Default build: optimised with debug info, asserts kept on.
#
# A single-config generator (Ninja, Makefiles) with no build type would build
# with no optimisation at all, so default to RelWithDebInfo.  Use
# -DCMAKE_BUILD_TYPE=Debug (pixi run configure-debug) for an unoptimised build
# to step through.
if (NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE)
	set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING
		"Build type: RelWithDebInfo (default, -O2 -g, asserts on) or Debug." FORCE)
endif()

# RelWithDebInfo is -O2 -g (/O2 /Zi on MSVC) but CMake also adds -DNDEBUG
# (/DNDEBUG), which would compile out assert() and the verbose pj_assert.
# Strip it so the optimised build still checks its asserts.  Release keeps
# NDEBUG.
get_property(_ani_languages GLOBAL PROPERTY ENABLED_LANGUAGES)
foreach(_lang IN LISTS _ani_languages)
	string(REGEX REPLACE "[-/]D[ ]*NDEBUG" ""
		CMAKE_${_lang}_FLAGS_RELWITHDEBINFO "${CMAKE_${_lang}_FLAGS_RELWITHDEBINFO}")
	string(STRIP "${CMAKE_${_lang}_FLAGS_RELWITHDEBINFO}" CMAKE_${_lang}_FLAGS_RELWITHDEBINFO)
endforeach()

if (PLATFORM STREQUAL "OS64")
	## iOS-specific
	message("Building for platform iOS.")
endif()

if (CMAKE_GENERATOR STREQUAL "Xcode")
	set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -D IS_BUNDLE")
endif()

## all build options
option(WITH_ANI  "Build Animator Pro." ON)
option(WITH_POCO "Build with the Poco scripting language." OFF)
option(USE_ASAN  "Use Clang Memory Address Sanitizer"      OFF)
option(USE_TSAN  "Use Clang Thread Sanitizer"              OFF)

# The address and thread sanitizers instrument memory in incompatible ways and
# cannot share a build.  Reject the combination up front so a misconfigured
# build fails at configure time rather than link time.
if (USE_ASAN AND USE_TSAN)
	message(FATAL_ERROR "USE_ASAN and USE_TSAN are mutually exclusive; enable at most one.")
endif()


if(CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
	# will not take effect without FORCE
	set(CMAKE_INSTALL_PREFIX "${CMAKE_BINARY_DIR}/bin" CACHE PATH "Install top-level directory" FORCE)
endif()

if (UNIX)
	if (USE_ASAN)
		set(CMAKE_C_FLAGS   "${CMAKE_C_FLAGS}   -fsanitize=address -g")
		set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -fsanitize=address -g")
	elseif (USE_TSAN)
		set(CMAKE_C_FLAGS   "${CMAKE_C_FLAGS}   -fsanitize=thread -g")
		set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -fsanitize=thread -g")
		set(CMAKE_EXE_LINKER_FLAGS    "${CMAKE_EXE_LINKER_FLAGS}    -fsanitize=thread")
		set(CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS} -fsanitize=thread")
		set(CMAKE_MODULE_LINKER_FLAGS "${CMAKE_MODULE_LINKER_FLAGS} -fsanitize=thread")
	endif()

	add_compile_options(
		-Wno-deprecated-declarations
		-Wno-incompatible-pointer-types
		-Wno-address-of-packed-member
		-Wno-format-security
		-Wno-null-pointer-subtraction
	)
endif()

# A variable read on a path that never set it is a bug: keep clang's
# -Wsometimes-uninitialized on wherever the compiler has it, and an error on
# Apple, where the test suite builds every file.
include(CheckCCompilerFlag)
check_c_compiler_flag(-Wsometimes-uninitialized HAVE_WSOMETIMES_UNINITIALIZED)
if (HAVE_WSOMETIMES_UNINITIALIZED)
	if (APPLE)
		add_compile_options($<$<COMPILE_LANGUAGE:C>:-Werror=sometimes-uninitialized>)
	else()
		add_compile_options($<$<COMPILE_LANGUAGE:C>:-Wsometimes-uninitialized>)
	endif()
endif()

if (APPLE)
	add_compile_options(
		-Wdeprecated-non-prototype
	)
endif()

## thirdparty dependencies
option(SDL_STATIC "" ON)
option(SDL_SHARED "" OFF)
option(BUILD_SHARED_LIBS "" OFF)

set(SDLIMAGE_VENDORED ON CACHE BOOL "" FORCE)
set(SDLIMAGE_AVIF OFF CACHE BOOL "" FORCE)
set(SDLIMAGE_WEBP OFF CACHE BOOL "" FORCE)

add_subdirectory(thirdparty/sdl3)
include_directories(thirdparty/sdl3/include)
add_subdirectory(thirdparty/sdl3_image)
include_directories(thirdparty/sdl3_image/include)
add_subdirectory(thirdparty/miniz)
include_directories(thirdparty/miniz
)
add_subdirectory(thirdparty/giflib)
include_directories(thirdparty/giflib)
include_directories(thirdparty/stb)


if (WITH_POCO)
	add_compile_definitions(-DWITH_POCO=1)
	add_subdirectory(thirdparty/imgui/imgui)
	include_directories(thirdparty/imgui/imgui)
	include_directories(thirdparty/imgui/imgui/backends)
	include_directories(thirdparty/imgui/imgui_club/imgui_memory_editor)

	# Build animhost first (needed by POE modules)
	add_subdirectory(src/animhost)

	# Poco builds its test suite only when it is the top-level project.  This
	# repository is Poco's home, so ask for it explicitly; foreign hosts that
	# embed poco/ get a test-free configure.
	set(POCO_BUILD_TESTS ON)

	# The examples are off for every embedder by default.  This tree already
	# built SDL3 above (thirdparty/sdl3), so opt in explicitly here rather than
	# letting Poco infer consent from the presence of an SDL3::SDL3 target.
	# Guarded so -DPOCO_BUILD_EXAMPLES=OFF on this tree's configure still wins.
	if (NOT DEFINED POCO_BUILD_EXAMPLES)
		set(POCO_BUILD_EXAMPLES ON)
	endif()

	# Add new standalone poco subproject
	add_subdirectory(poco)

	##!TODO: Fix this extension
	# add_subdirectory(thirdparty/imgui/ImGuiColorTextEdit)
	# include_directories(thirdparty/imgui/ImGuiColorTextEdit)
endif()


## main
## Gated so -DWITH_ANI=0 really does switch Animator off.  src/CMakeLists.txt
## adds all fourteen Animator static libraries at top level, so leaving this
## ungated built the whole host even for a poco-only configure.
if (WITH_ANI)
	add_subdirectory(src)
endif()

## POE modules (must come AFTER src so native .poe installs are not
## overwritten by the src/resource directory copy).  The loader fixtures
## inside build without Animator; the Ani-native modules are gated on
## WITH_ANI in src/poekit/CMakeLists.txt.
if (WITH_POCO)
	add_subdirectory(src/poekit)
endif()

## tests
## These link Animator's static libraries (trdfile, gfxlib, trdutil), so they
## exist only when Animator does.
if (APPLE AND WITH_ANI)
	add_subdirectory(tests)
endif()
