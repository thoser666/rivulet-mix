/*
 * Master Audio Mix plugin for OBS Studio - audio cycle tracking
 *
 * Decides when the per-track blocks belong to the same OBS audio cycle and
 * when that cycle is complete enough to be summed. Kept free of OBS
 * dependencies so it can be unit-tested standalone
 * (tests/test_master_mix_cycle.c).
 *
 * Copyright (C) 2026 Steffen Brumm
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** Maximum number of mixes a tracker can handle. */
#define MASTER_MIX_CYCLE_MAX_MIXES 8

/**
 * Tracks which mixes of one OBS audio cycle have delivered their block.
 *
 * OBS invokes every registered raw audio callback once per audio cycle and
 * passes the very same block timestamp to all of them, so only a changed
 * timestamp starts a new cycle - counting callbacks would make the stale
 * guard below fire inside a single cycle and finalise the same block several
 * times.
 *
 * A new timestamp also starts the arrival set from scratch: a cycle that
 * never completed (one mix stopped firing) must not leave its blocks in the
 * set, or the next cycle would finalise early and sum audio that is one
 * cycle old.
 *
 * A mix can stop being called altogether (the last source routed to that
 * track was removed, for example). Such a mix must not stall the bus
 * forever, so once it has missed two cycles it is declared silent for the
 * current one.
 *
 * A zero-initialised struct is a valid empty tracker; call
 * master_mix_cycle_reset() to select the number of mixes.
 */
struct master_mix_cycle {
	/** Number of mixes the tracker was reset with. */
	unsigned n_mixes;

	/** Mixes that have to deliver a block in every cycle. */
	uint32_t expected_mask;

	/** Mixes that already delivered in the current cycle. */
	uint32_t arrived_mask;

	/** Cycles seen so far; +1 for every new block timestamp. */
	uint64_t cycle_count;

	/** Cycle in which each mix last delivered. */
	uint64_t seen[MASTER_MIX_CYCLE_MAX_MIXES];

	/** Timestamp of the most recent block (cycle detection). */
	uint64_t last_timestamp;

	/** Frame count of the most recent block. */
	size_t frames;
};

/** Prepares the tracker for n_mixes mixes (clamped to
 *  MASTER_MIX_CYCLE_MAX_MIXES). */
void master_mix_cycle_reset(struct master_mix_cycle *tracker, unsigned n_mixes);

/**
 * Registers the block that just arrived for mix @p idx.
 *
 * Returns true once every expected mix has either delivered a block or been
 * declared silent for this cycle; the caller then sums the cycle, and the
 * tracker is ready for the next one.
 *
 * @p silent_mask, when not NULL, receives the mixes this call declared
 * silent: they have missed two cycles in a row, so they contribute silence
 * to the current cycle and the caller should clear their capture buffers
 * right away. These are only the *newly* declared mixes, so the caller
 * clears each buffer exactly once; a mix that delivers later in the same
 * cycle simply captures over the cleared buffer.
 *
 * Indices at or above the number of mixes the tracker was reset with are
 * ignored (and cannot complete a cycle).
 */
bool master_mix_cycle_add(struct master_mix_cycle *tracker, unsigned idx,
			  uint64_t timestamp, size_t frames,
			  uint32_t *silent_mask);
