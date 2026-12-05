cmake_minimum_required(VERSION 3.16 FATAL_ERROR)

# Animator-owned native POE modules.  They need Animator headers, the Animator
# POE helper, or Animator's legacy Pocorex ABI, so they live in the consumer
# tree rather than inside poco/.  The one host-neutral descriptor module is
# poco/examples/hello, which belongs to Poco and builds without Animator.
set(POEKIT_ANI_MODULES
    colorutl
    pstamp
    objpaint
)
set(POEKIT_TEST_ONLY_MODULES
    test_libs/noentry
    test_libs/nullret
    test_libs/badver
    test_libs/empty
)

# Animator-native POE modules, built with the Ani helper.  colorutl and pstamp
# are retained modules that explicitly request the legacy direct-function-table
# policy; objpaint is on the generic descriptor ABI and reaches Animator only
# through host services.
if(WITH_ANI)
    add_subdirectory(colorutl)
    add_subdirectory(pstamp)
    add_subdirectory(objpaint)
endif()

# Loader fixtures only; they deliberately exercise malformed legacy entries
# built against Animator's Pocorex headers.
add_subdirectory(test_libs/noentry)
add_subdirectory(test_libs/nullret)
add_subdirectory(test_libs/badver)
add_subdirectory(test_libs/empty)
