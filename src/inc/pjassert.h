#ifndef PJASSERT_H
#define PJASSERT_H

#include <assert.h>

#if defined(__GNUC__) || defined(__clang__)
#define WARN_UNUSED_RESULT __attribute__((warn_unused_result))
#else
#define WARN_UNUSED_RESULT
#endif

/* Number of pj_assert failures so far, so tests can check none fired. */
extern unsigned long pj_assert_failures;

/* Verbose logger. */
#ifndef NDEBUG
#if defined(__GNUC__) || defined(__clang__)

#if defined(_MSC_VER)
#define __ASSERT_FUNCTION __FUNCTION__
#else
#ifndef __ASSERT_FUNCTION
#define __ASSERT_FUNCTION __func__
#endif
#endif


#define pj_assert(expr) \
	pj_assert_fail((expr) ? 1 : 0, __FILE__, __LINE__, __ASSERT_FUNCTION, __STRING(expr))

extern int pj_assert_fail(int success, const char* file, unsigned int line, const char* func,
						  const char* str) WARN_UNUSED_RESULT;

#endif
#endif /* NDEBUG */

/* Simple logger. */
#ifndef pj_assert

#define pj_assert(expr) pj_assert_fail((expr) ? 1 : 0, __FILE__, __LINE__)

extern int pj_assert_fail(int success, const char* file, unsigned int line) WARN_UNUSED_RESULT;

#endif

#endif
