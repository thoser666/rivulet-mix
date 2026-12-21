#pragma once
#include "../obs-stub.h"

/* The integration tests are single-threaded; a plain sentinel is enough. */
typedef struct {
	int locked;
} pthread_mutex_t;

#define PTHREAD_MUTEX_INITIALIZER {0}
#define pthread_mutex_init_value(m) ((void)0)

static inline int pthread_mutex_init(pthread_mutex_t *mutex, const void *attr)
{
	UNUSED_PARAMETER(attr);
	if (mutex)
		mutex->locked = 0;
	return 0;
}

static inline int pthread_mutex_destroy(pthread_mutex_t *mutex)
{
	UNUSED_PARAMETER(mutex);
	return 0;
}

static inline int pthread_mutex_lock(pthread_mutex_t *mutex)
{
	if (mutex)
		mutex->locked = 1;
	return 0;
}

static inline int pthread_mutex_unlock(pthread_mutex_t *mutex)
{
	if (mutex)
		mutex->locked = 0;
	return 0;
}
