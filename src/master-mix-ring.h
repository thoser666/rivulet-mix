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

#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Largest channel count the ring accepts (matches OBS' MAX_AUDIO_CHANNELS). */
#define MASTER_MIX_RING_MAX_CHANNELS 8

/**
 * Single-producer / single-consumer ring of interleaved float frames.
 *
 * The audio thread is the only producer (push_planar), the recorder's writer
 * thread is the only consumer (read). Both sides use atomics only: the audio
 * thread never locks, allocates, waits for the disk or opens a file. When the
 * ring is full, new frames are dropped and counted instead of blocking the
 * audio thread.
 */
struct master_mix_ring {
	/* 64-bit monotonic frame counters; kept first so the MSVC interlocked
	 * helpers always see 8-byte aligned addresses. */
	volatile long long write_frame;
	volatile long long read_frame;
	volatile long long dropped_frames;

	float *samples;
	size_t capacity_frames;
	unsigned channels;
};

/**
 * Allocates the ring. @p capacity_frames must be a power of two and at least
 * 2; @p channels must be 1..MASTER_MIX_RING_MAX_CHANNELS. Call before the
 * audio thread starts using the ring.
 */
bool master_mix_ring_init(struct master_mix_ring *ring, unsigned channels,
			  size_t capacity_frames);

/** Frees the ring's sample buffer and clears the structure. */
void master_mix_ring_free(struct master_mix_ring *ring);

/**
 * Producer (audio thread). Copies up to @p frames interleaved frames from the
 * planar float planes into the ring. Missing planes are copied as silence.
 * Returns the number of frames written; frames that did not fit are dropped
 * and counted (see master_mix_ring_dropped_frames). No allocation, no I/O.
 */
size_t master_mix_ring_push_planar(struct master_mix_ring *ring,
				   const float *const *planes, size_t frames);

/**
 * Consumer (writer thread). Copies up to @p max_frames interleaved frames out
 * of the ring. Returns the number of frames read.
 */
size_t master_mix_ring_read(struct master_mix_ring *ring,
			    float *out_interleaved, size_t max_frames);

/** Frames currently waiting to be read. */
size_t master_mix_ring_available(const struct master_mix_ring *ring);

/** Frames dropped because the ring was full since it was created. */
unsigned long long
master_mix_ring_dropped_frames(const struct master_mix_ring *ring);

#ifdef __cplusplus
}
#endif
