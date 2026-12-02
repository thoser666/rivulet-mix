/*
 * Master Audio Mix plugin for OBS Studio - audio cycle tracking
 *
 * Copyright (C) 2026 Steffen Brumm
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#include <string.h>

#include "master-mix-cycle.h"

void master_mix_cycle_reset(struct master_mix_cycle *tracker, unsigned n_mixes)
{
	if (!tracker)
		return;

	if (n_mixes > MASTER_MIX_CYCLE_MAX_MIXES)
		n_mixes = MASTER_MIX_CYCLE_MAX_MIXES;

	memset(tracker, 0, sizeof(*tracker));
	tracker->n_mixes = n_mixes;
	tracker->expected_mask =
		n_mixes >= 32 ? 0xFFFFFFFFu : ((1u << n_mixes) - 1u);
}

bool master_mix_cycle_add(struct master_mix_cycle *tracker, unsigned idx,
			  uint64_t timestamp, size_t frames,
			  uint32_t *silent_mask)
{
	if (silent_mask)
		*silent_mask = 0;
	if (!tracker || idx >= tracker->n_mixes)
		return false;

	const uint32_t bit = 1u << idx;

	/* Only a new timestamp starts a new cycle, and it starts it with an
	 * empty arrival set: blocks of a cycle that never completed must not
	 * count towards the next one (see the header). */
	if (timestamp != tracker->last_timestamp) {
		tracker->cycle_count++;
		tracker->arrived_mask = 0;
	}

	tracker->seen[idx] = tracker->cycle_count;
	tracker->last_timestamp = timestamp;
	tracker->frames = frames;
	tracker->arrived_mask |= bit;

	/* Report the mixes this call declares silent. Doing this per call (and
	 * not once at completion) lets the caller clear their buffers before a
	 * late block of the same cycle captures real data over them. */
	uint32_t silent = 0;
	if (tracker->arrived_mask != tracker->expected_mask) {
		for (unsigned i = 0; i < MASTER_MIX_CYCLE_MAX_MIXES; i++) {
			const uint32_t other = 1u << i;
			if (!(tracker->expected_mask & other))
				continue;
			if (tracker->arrived_mask & other)
				continue;
			if (tracker->cycle_count - tracker->seen[i] >= 2) {
				silent |= other;
				tracker->arrived_mask |= other;
			}
		}
	}

	if (silent_mask)
		*silent_mask = silent;

	if (tracker->arrived_mask != tracker->expected_mask)
		return false;

	tracker->arrived_mask = 0;
	return true;
}
