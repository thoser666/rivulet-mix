/*
 * Unit tests for the audio cycle tracker (src/master-mix-cycle.c)
 *
 * No OBS dependency, no audio: these tests model what OBS' audio thread does
 * to the raw mix callbacks (one call per mix per cycle, identical timestamps
 * within a cycle) and assert when the tracker finalises a cycle.
 *
 * Copyright (C) 2026 Steffen Brumm
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#include <stdio.h>
#include <stdlib.h>

#include "master-mix-cycle.h"

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond)                                                          \
	do {                                                                 \
		g_checks++;                                                  \
		if (!(cond)) {                                               \
			g_failures++;                                        \
			fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__,        \
				__LINE__, #cond);                            \
		}                                                            \
	} while (0)

/* AUDIO_OUTPUT_FRAMES, libobs/media-io/audio-io.h */
#define BLOCK_FRAMES 1024

#define MIXES 6

/* Delivers one block per mix in ascending order and returns whether the last
 * block completed the cycle. */
static bool feed_cycle(struct master_mix_cycle *tracker, uint64_t timestamp,
		       uint32_t *silent_mask)
{
	bool complete = false;
	for (unsigned i = 0; i < MIXES; i++)
		complete = master_mix_cycle_add(tracker, i, timestamp,
						BLOCK_FRAMES, silent_mask);
	return complete;
}

/* ---------------------------------------------------------------------- */
/* Completion                                                              */
/* ---------------------------------------------------------------------- */

static void test_completes_on_the_last_block(void)
{
	struct master_mix_cycle tracker;
	master_mix_cycle_reset(&tracker, MIXES);

	uint32_t silent = 0xFFFFFFFFu;
	for (unsigned i = 0; i < MIXES - 1; i++)
		CHECK(!master_mix_cycle_add(&tracker, i, 1000, BLOCK_FRAMES,
					    &silent));

	CHECK(master_mix_cycle_add(&tracker, MIXES - 1, 1000, BLOCK_FRAMES,
				   &silent));
	CHECK(silent == 0);
	CHECK(tracker.cycle_count == 1);
	CHECK(tracker.frames == BLOCK_FRAMES);
	CHECK(tracker.arrived_mask == 0);
}

static void test_block_order_does_not_matter(void)
{
	struct master_mix_cycle tracker;
	master_mix_cycle_reset(&tracker, MIXES);

	/* Descending order, as a different scheduler could deliver it. */
	for (unsigned i = MIXES; i > 1; i--)
		CHECK(!master_mix_cycle_add(&tracker, i - 1, 1000,
					    BLOCK_FRAMES, NULL));
	CHECK(master_mix_cycle_add(&tracker, 0, 1000, BLOCK_FRAMES, NULL));
}

static void test_one_timestamp_starts_one_cycle(void)
{
	struct master_mix_cycle tracker;
	master_mix_cycle_reset(&tracker, MIXES);

	/* All six callbacks of a cycle share the timestamp: the counter must
	 * advance once, not six times, or the stale guard below would fire
	 * inside a single cycle. */
	feed_cycle(&tracker, 1000, NULL);
	CHECK(tracker.cycle_count == 1);

	feed_cycle(&tracker, 2000, NULL);
	CHECK(tracker.cycle_count == 2);

	feed_cycle(&tracker, 3000, NULL);
	CHECK(tracker.cycle_count == 3);
}

static void test_flagship_block_of_a_cycle_completes_once(void)
{
	struct master_mix_cycle tracker;
	master_mix_cycle_reset(&tracker, MIXES);

	for (unsigned cycle = 0; cycle < 10; cycle++) {
		const uint64_t ts = 1000 + cycle * 21333333ull;

		/* Alternate the order so a mixture of "last block" positions
		 * is covered. */
		bool complete = false;
		if (cycle % 2 == 0) {
			complete = feed_cycle(&tracker, ts, NULL);
		} else {
			complete = true;
			for (unsigned i = MIXES; i > 0; i--)
				complete = master_mix_cycle_add(
					&tracker, i - 1, ts, BLOCK_FRAMES,
					NULL);
		}
		CHECK(complete);
	}
	CHECK(tracker.cycle_count == 10);
}

/* ---------------------------------------------------------------------- */
/* Stale mixes                                                             */
/* ---------------------------------------------------------------------- */

static void test_partial_first_cycle_waits_for_the_next_one(void)
{
	struct master_mix_cycle tracker;
	master_mix_cycle_reset(&tracker, MIXES);

	/* Cycle 1: mix 5 never fires. seen[] is still 0, so the "missing for
	 * two cycles" rule cannot trigger yet - the cycle simply does not
	 * complete. */
	for (unsigned i = 0; i < MIXES - 1; i++)
		CHECK(!master_mix_cycle_add(&tracker, i, 1000, BLOCK_FRAMES,
					    NULL));

	/* Cycle 2: mix 5 has now been unseen for two cycles and counts as
	 * silence from the first block on. */
	uint32_t silent = 0;
	CHECK(!master_mix_cycle_add(&tracker, 0, 2000, BLOCK_FRAMES, &silent));
	CHECK(silent == (1u << (MIXES - 1)));

	bool complete = false;
	for (unsigned i = 1; i < MIXES - 1; i++)
		complete = master_mix_cycle_add(&tracker, i, 2000,
						BLOCK_FRAMES, &silent);
	CHECK(complete);
	/* Only the call that declares the silence reports it. */
	CHECK(silent == 0);
}

static void test_mix_that_stops_firing_becomes_silent(void)
{
	struct master_mix_cycle tracker;
	master_mix_cycle_reset(&tracker, MIXES);

	/* Cycle 1: everything arrives. */
	CHECK(feed_cycle(&tracker, 1000, NULL));

	/* Cycle 2: mix 5 is gone, but has only missed one cycle so far. */
	for (unsigned i = 0; i < MIXES - 1; i++)
		CHECK(!master_mix_cycle_add(&tracker, i, 2000, BLOCK_FRAMES,
					    NULL));

	/* Cycle 3: the first block declares mix 5 silent. */
	uint32_t silent = 0;
	CHECK(!master_mix_cycle_add(&tracker, 0, 3000, BLOCK_FRAMES, &silent));
	CHECK(silent == (1u << (MIXES - 1)));

	bool complete = false;
	for (unsigned i = 1; i < MIXES - 1; i++)
		complete = master_mix_cycle_add(&tracker, i, 3000,
						BLOCK_FRAMES, &silent);
	CHECK(complete);
	CHECK(tracker.cycle_count == 3);

	/* Cycle 4: mix 5 is still gone, so it is declared silent again. */
	CHECK(!master_mix_cycle_add(&tracker, 0, 4000, BLOCK_FRAMES, &silent));
	CHECK(silent == (1u << (MIXES - 1)));
}

static void test_late_block_replaces_the_silent_declaration(void)
{
	struct master_mix_cycle tracker;
	master_mix_cycle_reset(&tracker, MIXES);

	CHECK(feed_cycle(&tracker, 1000, NULL));
	for (unsigned i = 0; i < MIXES - 1; i++)
		CHECK(!master_mix_cycle_add(&tracker, i, 2000, BLOCK_FRAMES,
					    NULL));

	/* Cycle 3: mix 5 is declared silent at the first block but still
	 * delivers later in the same cycle, before the cycle completes. The
	 * real block is captured over the cleared buffer, and the declaration
	 * is not reported a second time. */
	uint32_t silent = 0;
	CHECK(!master_mix_cycle_add(&tracker, 0, 3000, BLOCK_FRAMES, &silent));
	CHECK(silent == (1u << (MIXES - 1)));
	CHECK(!master_mix_cycle_add(&tracker, MIXES - 1, 3000, BLOCK_FRAMES,
				    &silent));
	CHECK(silent == 0);

	bool complete = false;
	for (unsigned i = 1; i < MIXES - 1; i++)
		complete = master_mix_cycle_add(&tracker, i, 3000,
						BLOCK_FRAMES, &silent);
	CHECK(complete);
	CHECK(silent == 0);
}

static void test_silent_mask_cleared_for_rejected_blocks(void)
{
	struct master_mix_cycle tracker;
	master_mix_cycle_reset(&tracker, MIXES);

	uint32_t silent = 0xFFFFFFFFu;
	CHECK(!master_mix_cycle_add(&tracker, MIXES, 1000, BLOCK_FRAMES,
				    &silent));
	CHECK(silent == 0);
	CHECK(tracker.arrived_mask == 0);
	CHECK(tracker.cycle_count == 0);
}

/* ---------------------------------------------------------------------- */
/* Configuration                                                           */
/* ---------------------------------------------------------------------- */

static void test_reset_selects_the_number_of_mixes(void)
{
	struct master_mix_cycle tracker;

	master_mix_cycle_reset(&tracker, 2);
	CHECK(tracker.expected_mask == 0x3);
	CHECK(!master_mix_cycle_add(&tracker, 0, 1000, BLOCK_FRAMES, NULL));
	CHECK(master_mix_cycle_add(&tracker, 1, 1000, BLOCK_FRAMES, NULL));

	master_mix_cycle_reset(&tracker, 0);
	CHECK(tracker.expected_mask == 0);
	CHECK(tracker.cycle_count == 0);

	/* Clamped to MASTER_MIX_CYCLE_MAX_MIXES instead of shifting out of
	 * range. */
	master_mix_cycle_reset(&tracker, 99);
	CHECK(tracker.expected_mask ==
	      (1u << MASTER_MIX_CYCLE_MAX_MIXES) - 1u);
}

static void test_out_of_range_mix_is_ignored(void)
{
	struct master_mix_cycle tracker;
	master_mix_cycle_reset(&tracker, MIXES);

	uint32_t silent = 0xFFFFFFFFu;
	CHECK(!master_mix_cycle_add(&tracker, MIXES, 1000, BLOCK_FRAMES,
				    &silent));
	CHECK(!master_mix_cycle_add(&tracker, MASTER_MIX_CYCLE_MAX_MIXES, 1000,
				    BLOCK_FRAMES, NULL));
	CHECK(!master_mix_cycle_add(&tracker, 1000, 1000, BLOCK_FRAMES, NULL));

	/* Rejected blocks must not look like a cycle start. */
	CHECK(tracker.cycle_count == 0);
	CHECK(tracker.last_timestamp == 0);
	CHECK(tracker.frames == 0);
}

static void test_duplicate_block_after_completion(void)
{
	struct master_mix_cycle tracker;
	master_mix_cycle_reset(&tracker, MIXES);

	CHECK(feed_cycle(&tracker, 1000, NULL));
	/* A repeated callback with the same timestamp belongs to the cycle
	 * that just finished; it must neither finalise again nor start a new
	 * cycle. */
	CHECK(!master_mix_cycle_add(&tracker, 0, 1000, BLOCK_FRAMES, NULL));
	CHECK(tracker.cycle_count == 1);
}

/* ---------------------------------------------------------------------- */

int main(void)
{
	test_completes_on_the_last_block();
	test_block_order_does_not_matter();
	test_one_timestamp_starts_one_cycle();
	test_flagship_block_of_a_cycle_completes_once();
	test_partial_first_cycle_waits_for_the_next_one();
	test_mix_that_stops_firing_becomes_silent();
	test_late_block_replaces_the_silent_declaration();
	test_silent_mask_cleared_for_rejected_blocks();
	test_reset_selects_the_number_of_mixes();
	test_out_of_range_mix_is_ignored();
	test_duplicate_block_after_completion();

	printf("%d checks, %d failures\n", g_checks, g_failures);
	return g_failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
