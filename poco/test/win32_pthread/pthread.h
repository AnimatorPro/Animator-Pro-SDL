/* pthread.h - the slice of POSIX threads Poco's tests use, over Win32.
 *
 * Windows has no pthreads.  poco/test/CMakeLists.txt puts this directory on
 * the include path on Windows only, so the tests' #include <pthread.h> finds
 * it there and the real one everywhere else.
 *
 * Covered: create/join, mutexes and condition variables (with their static
 * initialisers), and attributes carrying a stack size.  pthread_attr_setstack
 * is refused: Windows cannot run a thread on a stack the caller allocated.
 */
#ifndef POCO_TEST_WIN32_PTHREAD_H
#define POCO_TEST_WIN32_PTHREAD_H

#include <errno.h>
#include <process.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#define BYTE WIN_BYTE /* Poco's BYTE is int8_t; see poco_windows.h */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#undef BYTE

typedef HANDLE pthread_t;
typedef SRWLOCK pthread_mutex_t;
typedef CONDITION_VARIABLE pthread_cond_t;
typedef struct {
	size_t stack_size;
} pthread_attr_t;

#define PTHREAD_MUTEX_INITIALIZER SRWLOCK_INIT
#define PTHREAD_COND_INITIALIZER CONDITION_VARIABLE_INIT

typedef struct {
	void* (*start)(void*);
	void* arg;
} Pthread_win32_start;

static inline unsigned __stdcall pthread_win32_trampoline(void* data)
{
	Pthread_win32_start start = *(Pthread_win32_start*)data;

	free(data);
	start.start(start.arg);
	return 0;
}

static inline int pthread_attr_init(pthread_attr_t* attr)
{
	attr->stack_size = 0;
	return 0;
}

static inline int pthread_attr_destroy(pthread_attr_t* attr)
{
	(void)attr;
	return 0;
}

static inline int pthread_attr_setstacksize(pthread_attr_t* attr, size_t size)
{
	attr->stack_size = size;
	return 0;
}

static inline int pthread_attr_setstack(pthread_attr_t* attr, void* stack, size_t size)
{
	(void)attr;
	(void)stack;
	(void)size;
	return ENOTSUP;
}

/* The result of start is not kept: pthread_join hands back NULL. */
static inline int pthread_create(pthread_t* thread, const pthread_attr_t* attr, void* (*start)(void*),
						  void* arg)
{
	Pthread_win32_start* data = malloc(sizeof(*data));
	unsigned size = attr != NULL ? (unsigned)attr->stack_size : 0;
	uintptr_t handle;

	if (data == NULL) {
		return EAGAIN;
	}
	data->start = start;
	data->arg = arg;
	/* the size is the whole reservation, as a pthread stack size is */
	handle = _beginthreadex(NULL, size, pthread_win32_trampoline, data,
							size != 0 ? STACK_SIZE_PARAM_IS_A_RESERVATION : 0, NULL);
	if (handle == 0) {
		free(data);
		return EAGAIN;
	}
	*thread = (HANDLE)handle;
	return 0;
}

static inline int pthread_join(pthread_t thread, void** result)
{
	if (WaitForSingleObject(thread, INFINITE) != WAIT_OBJECT_0) {
		return EINVAL;
	}
	CloseHandle(thread);
	if (result != NULL) {
		*result = NULL;
	}
	return 0;
}

static inline int pthread_mutex_init(pthread_mutex_t* mutex, const void* attr)
{
	(void)attr;
	InitializeSRWLock(mutex);
	return 0;
}

static inline int pthread_mutex_destroy(pthread_mutex_t* mutex)
{
	(void)mutex;
	return 0;
}

static inline int pthread_mutex_lock(pthread_mutex_t* mutex)
{
	AcquireSRWLockExclusive(mutex);
	return 0;
}

static inline int pthread_mutex_unlock(pthread_mutex_t* mutex)
{
	ReleaseSRWLockExclusive(mutex);
	return 0;
}

static inline int pthread_cond_init(pthread_cond_t* cond, const void* attr)
{
	(void)attr;
	InitializeConditionVariable(cond);
	return 0;
}

static inline int pthread_cond_destroy(pthread_cond_t* cond)
{
	(void)cond;
	return 0;
}

static inline int pthread_cond_wait(pthread_cond_t* cond, pthread_mutex_t* mutex)
{
	return SleepConditionVariableSRW(cond, mutex, INFINITE, 0) ? 0 : EINVAL;
}

static inline int pthread_cond_signal(pthread_cond_t* cond)
{
	WakeConditionVariable(cond);
	return 0;
}

static inline int pthread_cond_broadcast(pthread_cond_t* cond)
{
	WakeAllConditionVariable(cond);
	return 0;
}

#endif /* POCO_TEST_WIN32_PTHREAD_H */
