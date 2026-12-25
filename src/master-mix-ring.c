/*
 * Master Audio Mix plugin for OBS Studio
 *
 * Copyright (C) 2026 Steffen Brumm
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program. If not, see <https://www.gnu.org/licenses/>.
 */

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#if defined(_MSC_VER)
#include <intrin.h>
#endif

#include "master-mix-ring.h"

/* Small acquire/release wrappers. MSVC does not ship C11 atomics for every
 * toolset the plugin builds with, so use its interlocked intrinsics there and
 * GCC/Clang's __atomic builtins everywhere else. Only one side writes each
 * counter, so no compare-and-swap loop is needed. */

static long long ring_load(const volatile long long *value)
{
#if defined(_MSC_VER)
	return (long long)_InterlockedCompareExchange64(
		(volatile __int64 *)value, 0, 0);
#else
	return __atomic_load_n(value, __ATOMIC_ACQUIRE);
#endif
}

static void ring_store(volatile long long *value, long long next)
{
#if defined(_MSC_VER)
	_InterlockedExchange64((volatile __int64 *)value, (__int64)next);
#else
	__atomic_store_n(value, next, __ATOMIC_RELEASE);
#endif
}

bool master_mix_ring_init(struct master_mix_ring *ring, unsigned channels,
			  size_t capacity_frames)
{
	if (!ring)
		return false;
	memset(ring, 0, sizeof(*ring));

	if (channels == 0 || channels > MASTER_MIX_RING_MAX_CHANNELS)
		return false;
	if (capacity_frames < 2 ||
	    (capacity_frames & (capacity_frames - 1)) != 0)
		return false;
	if (capacity_frames > SIZE_MAX / channels / sizeof(float))
		return false;

	ring->samples = calloc(capacity_frames * channels, sizeof(float));
	if (!ring->samples)
		return false;
	ring->capacity_frames = capacity_frames;
	ring->channels = channels;
	return true;
}

void master_mix_ring_free(struct master_mix_ring *ring)
{
	if (!ring)
		return;
	free(ring->samples);
	memset(ring, 0, sizeof(*ring));
}

size_t master_mix_ring_push_planar(struct master_mix_ring *ring,
				   const float *const *planes, size_t frames)
{
	if (!ring || !ring->samples || !planes || frames == 0)
		return 0;

	const size_t capacity = ring->capacity_frames;
	const unsigned channels = ring->channels;
	const size_t mask = capacity - 1;

	const long long write = ring_load(&ring->write_frame);
	const long long read = ring_load(&ring->read_frame);
	const size_t used = (size_t)(write - read);
	const size_t free_frames = used >= capacity ? 0 : capacity - used;
	const size_t take = frames < free_frames ? frames : free_frames;

	for (size_t f = 0; f < take; f++) {
		const size_t slot =
			(size_t)(write + (long long)f) & mask;
		float *dst = ring->samples + slot * channels;
		for (unsigned c = 0; c < channels; c++)
			dst[c] = planes[c] ? planes[c][f] : 0.0f;
	}

	if (take > 0)
		ring_store(&ring->write_frame, write + (long long)take);

	if (take < frames) {
		const long long dropped = ring_load(&ring->dropped_frames);
		ring_store(&ring->dropped_frames,
			   dropped + (long long)(frames - take));
	}
	return take;
}

size_t master_mix_ring_read(struct master_mix_ring *ring,
			    float *out_interleaved, size_t max_frames)
{
	if (!ring || !ring->samples || !out_interleaved || max_frames == 0)
		return 0;
	if (ring->channels == 0 || ring->capacity_frames < 2)
		return 0;

	const size_t capacity = ring->capacity_frames;
	const unsigned channels = ring->channels;
	const size_t mask = capacity - 1;

	const long long read = ring_load(&ring->read_frame);
	const long long write = ring_load(&ring->write_frame);
	const size_t available =
		write > read ? (size_t)(write - read) : 0;
	const size_t take = max_frames < available ? max_frames : available;

	for (size_t f = 0; f < take; f++) {
		const size_t slot = (size_t)(read + (long long)f) & mask;
		const float *src = ring->samples + slot * channels;
		float *dst = out_interleaved + f * channels;
		for (unsigned c = 0; c < channels; c++)
			dst[c] = src[c];
	}

	if (take > 0)
		ring_store(&ring->read_frame, read + (long long)take);
	return take;
}

size_t master_mix_ring_available(const struct master_mix_ring *ring)
{
	if (!ring || !ring->samples)
		return 0;
	const long long write = ring_load(&ring->write_frame);
	const long long read = ring_load(&ring->read_frame);
	if (write <= read)
		return 0;
	const size_t used = (size_t)(write - read);
	return used > ring->capacity_frames ? ring->capacity_frames : used;
}

unsigned long long
master_mix_ring_dropped_frames(const struct master_mix_ring *ring)
{
	if (!ring)
		return 0;
	return (unsigned long long)ring_load(&ring->dropped_frames);
}
