/*
 * Master Audio Mix plugin for OBS Studio - byte ring buffer
 *
 * The PulseAudio device output queues resampled audio in a byte FIFO and
 * drains it from the stream write callback (see master-mix-output-pulse.c).
 * OBS itself has that FIFO, but which header provides it changed:
 *
 *   - up to OBS 32: util/circlebuf.h
 *   - OBS 33 and later: util/deque.h (circlebuf.h was removed upstream)
 *
 * Both are installed, private-ish OBS headers - a plugin can only use them
 * because the SDK ships them - and both are a byte FIFO with the same
 * append/pop/size semantics. This header includes whichever one the installed
 * OBS actually provides and exposes that as one type and four calls, so the
 * backend compiles against every OBS from 30 through the current release
 * instead of pinning itself to one of the two header names.
 *
 * Copyright (C) 2026 Steffen Brumm
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#pragma once

#include <stddef.h>

#if defined(__has_include)
#if __has_include(<util/circlebuf.h>)
#define MM_OBS_HAVE_CIRCLEBUF 1
#endif
#endif

#ifdef MM_OBS_HAVE_CIRCLEBUF

#include <util/circlebuf.h>

typedef struct circlebuf mm_ring_buffer;

static inline void mm_ring_buffer_init(mm_ring_buffer *ring)
{
	circlebuf_init(ring);
}

static inline void mm_ring_buffer_free(mm_ring_buffer *ring)
{
	circlebuf_free(ring);
}

static inline void mm_ring_buffer_push_back(mm_ring_buffer *ring,
					    const void *data, size_t size)
{
	circlebuf_push_back(ring, data, size);
}

static inline void mm_ring_buffer_pop_front(mm_ring_buffer *ring, void *data,
					    size_t size)
{
	circlebuf_pop_front(ring, data, size);
}

#else /* OBS 33: util/deque.h replaced util/circlebuf.h */

#include <util/deque.h>

typedef struct deque mm_ring_buffer;

static inline void mm_ring_buffer_init(mm_ring_buffer *ring)
{
	deque_init(ring);
}

static inline void mm_ring_buffer_free(mm_ring_buffer *ring)
{
	deque_free(ring);
}

static inline void mm_ring_buffer_push_back(mm_ring_buffer *ring,
					    const void *data, size_t size)
{
	deque_push_back(ring, data, size);
}

static inline void mm_ring_buffer_pop_front(mm_ring_buffer *ring, void *data,
					    size_t size)
{
	deque_pop_front(ring, data, size);
}

#endif

/** Number of bytes currently queued. */
static inline size_t mm_ring_buffer_size(const mm_ring_buffer *ring)
{
	return ring->size;
}
