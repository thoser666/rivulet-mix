/*
 * Unit tests for the bus -> OBS timestamp arithmetic (src/master-mix-ts.h)
 *
 * No OBS dependency, no audio: these tests model libobs' audio-cycle clock
 * and assert the invariants our timestamp has to satisfy so that OBS never
 * enters add_audio_buffering(). Run with CTest.
 *
 * Copyright (C) 2026
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#include <stdio.h>
#include <stdlib.h>

#include "master-mix-ts.h"

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond)                                                          \
	do {                                                                 \
		g_checks++;                                                  \
		if (!(cond)) {                                                \
			g_failures++;                                         \
			fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__,         \
				__LINE__, #cond);                             \
		}                                                             \
	} while (0)

/* AUDIO_OUTPUT_FRAMES, libobs/media-io/audio-io.h */
#define BLOCK_FRAMES 1024ULL

/* Number of simulated audio cycles per rate. The pre-fix lag only crossed
 * one audio frame after a few minutes of playback, so sweeping a few
 * million cycles (hours of audio) is what it takes to see the long-term
 * behaviour. */
#define CYCLES 2000000ULL

/* Sample rates we check: the realistic OBS mix rates plus 32 kHz, which is
 * the interesting special case because audio_frames_to_ns() divides
 * exactly there. */
static const uint32_t k_rates[] = {32000, 44100, 48000, 96000, 192000};

/* True if frames * 1e9 / rate has no remainder, i.e. libobs' truncation
 * cannot make the cycle clock drift away from a recomputed block length. */
static int block_length_is_exact(uint32_t sample_rate)
{
	return master_mix_ts_frames_to_ns(BLOCK_FRAMES, sample_rate) *
		       sample_rate ==
	       BLOCK_FRAMES * 1000000000ULL;
}

/* ---------------------------------------------------------------------- */
/* Model of libobs' audio-cycle clock                                      */
/* ---------------------------------------------------------------------- */

/* Faithful model of what the raw mix callback observes. libobs'
 * audio_thread() computes
 *
 *     audio_time = start_time + audio_frames_to_ns(rate, samples)
 *
 * with samples growing by AUDIO_OUTPUT_FRAMES per cycle
 * (libobs/media-io/audio-io.c), and audio_callback() passes ts.start =
 * audio_time on to do_audio_output(). Because audio_frames_to_ns()
 * truncates, the distance between two consecutive cycle starts is *not*
 * constant - it alternates between floor() and floor()+1 ns. */
static uint64_t obs_cycle_start(uint64_t origin, uint64_t cycle,
				uint32_t sample_rate)
{
	return origin + master_mix_ts_frames_to_ns(cycle * BLOCK_FRAMES,
						   sample_rate);
}

/* The formula the plugin used before the lead was introduced: stamp the
 * block one block later, with the block length recomputed from the frame
 * count. Kept so the tests can prove it was wrong. */
static uint64_t prefix_timestamp(uint64_t cycle_start_ns,
				 uint32_t sample_rate)
{
	return cycle_start_ns +
	       master_mix_ts_frames_to_ns(BLOCK_FRAMES, sample_rate);
}

/* ---------------------------------------------------------------------- */
/* master_mix_ts_frames_to_ns                                              */
/* ---------------------------------------------------------------------- */

static void test_frames_to_ns_truncates_like_libobs(void)
{
	/* 1024 frames is 21.333333 ms at 48 kHz; libobs drops the remainder,
	 * so the result is a nanosecond short of the exact value. Anything
	 * that assumed the exact value would be off on every block. */
	CHECK(master_mix_ts_frames_to_ns(BLOCK_FRAMES, 48000) == 21333333ULL);
	CHECK(master_mix_ts_frames_to_ns(BLOCK_FRAMES, 44100) == 23219954ULL);
	CHECK(master_mix_ts_frames_to_ns(BLOCK_FRAMES, 96000) == 10666666ULL);
	CHECK(master_mix_ts_frames_to_ns(BLOCK_FRAMES, 192000) == 5333333ULL);
	CHECK(master_mix_ts_frames_to_ns(0, 48000) == 0);
}

static void test_frames_to_ns_zero_rate_is_zero(void)
{
	/* Defensive: a zero rate must not divide by zero. */
	CHECK(master_mix_ts_frames_to_ns(BLOCK_FRAMES, 0) == 0);
	CHECK(master_mix_ts_frames_to_ns(BLOCK_FRAMES, 1) ==
	      BLOCK_FRAMES * 1000000000ULL);
}

static void test_exact_division_rates_exist(void)
{
	/* 32 kHz divides exactly, so there is no truncation drift there at
	 * all - the reason the pre-fix bug showed up on some machines and
	 * not on others. Pinned here so a change in libobs' arithmetic is
	 * noticed. */
	CHECK(block_length_is_exact(32000));
	CHECK(!block_length_is_exact(48000));
	CHECK(!block_length_is_exact(44100));
	CHECK(!block_length_is_exact(96000));
}

/* ---------------------------------------------------------------------- */
/* The cycle length is not constant                                        */
/* ---------------------------------------------------------------------- */

static void test_cycle_length_is_not_constant(void)
{
	/* This is why a fixed block length cannot track OBS: at 48 kHz
	 * consecutive cycle starts are 21333333, 21333333, 21333334, ... ns
	 * apart. If this ever stops holding, OBS changed the truncation
	 * behaviour and the lead has to be re-validated. */
	const uint64_t origin = 1000000000ULL;
	uint64_t prev = obs_cycle_start(origin, 1, 48000);
	int saw_short = 0;
	int saw_long = 0;

	for (uint64_t cycle = 2; cycle <= 12; cycle++) {
		const uint64_t now = obs_cycle_start(origin, cycle, 48000);
		const uint64_t delta = now - prev;

		CHECK(delta == 21333333ULL || delta == 21333334ULL);
		if (delta == 21333333ULL)
			saw_short++;
		else if (delta == 21333334ULL)
			saw_long++;
		prev = now;
	}

	CHECK(saw_short > 0);
	CHECK(saw_long > 0);
}

/* ---------------------------------------------------------------------- */
/* The shipped timestamp                                                   */
/* ---------------------------------------------------------------------- */

/* The invariant that keeps OBS out of add_audio_buffering():
 *
 *     next_cycle_start <= ts < next_cycle_start + TS_SMOOTHING_THRESHOLD
 *
 * Lower bound: if ts drops below source->audio_ts - which discard_audio()
 * pins to the next cycle start - obs-source.c calls reset_audio_data() and
 * audio_ts lands on the drifting smoothed series instead of the exact cycle
 * clock. From then on audio_callback() buffers on every single cycle.
 *
 * Upper bound: past TS_SMOOTHING_THRESHOLD OBS stops taking the push_back
 * path and places the block far into the future, which grows the source's
 * input buffer until MAX_BUF_SIZE drops the audio. */
static void test_timestamp_stays_inside_the_window(uint32_t sample_rate)
{
	const uint64_t origin = 1000000000ULL;
	uint64_t prev_ts = 0;

	for (uint64_t cycle = 1; cycle <= CYCLES; cycle++) {
		const uint64_t cycle_start =
			obs_cycle_start(origin, cycle, sample_rate);
		const uint64_t next_cycle_start =
			obs_cycle_start(origin, cycle + 1, sample_rate);
		const uint64_t ts = master_mix_ts_source_timestamp(
			cycle_start, BLOCK_FRAMES, sample_rate);

		if (ts < next_cycle_start) {
			g_checks++;
			g_failures++;
			fprintf(stderr,
				"FAIL %s:%d: %u Hz cycle %llu: ts %llu < "
				"next cycle start %llu (lag %lld ns)\n",
				__FILE__, __LINE__, sample_rate,
				(unsigned long long)cycle,
				(unsigned long long)ts,
				(unsigned long long)next_cycle_start,
				(long long)(next_cycle_start - ts));
			return;
		}
		if (ts - next_cycle_start >= MASTER_MIX_TS_MAX_LEAD_NS) {
			g_checks++;
			g_failures++;
			fprintf(stderr,
				"FAIL %s:%d: %u Hz cycle %llu: ts is %llu ns "
				"ahead of the cycle start, OBS would leave the "
				"push_back path\n",
				__FILE__, __LINE__, sample_rate,
				(unsigned long long)cycle,
				(unsigned long long)(ts -
						      next_cycle_start));
			return;
		}
		if (cycle > 1 && ts <= prev_ts) {
			g_checks++;
			g_failures++;
			fprintf(stderr,
				"FAIL %s:%d: %u Hz cycle %llu: timestamp not "
				"strictly increasing\n",
				__FILE__, __LINE__, sample_rate,
				(unsigned long long)cycle);
			return;
		}

		g_checks++;
		prev_ts = ts;
	}
}

/* ---------------------------------------------------------------------- */
/* Regression guard for the pre-fix formula                                */
/* ---------------------------------------------------------------------- */

static void test_prefix_formula_would_have_failed(void)
{
	/* Without the lead, the timestamp is short of the next cycle start on
	 * some cycles - exactly what drags audio_ts onto the drifting smoothed
	 * series. If this ever stops failing, the lead can go away; until then
	 * it has to stay. */
	const uint64_t origin = 1000000000ULL;
	int inexact_rates = 0;

	for (unsigned i = 0; i < sizeof(k_rates) / sizeof(k_rates[0]); i++) {
		const uint32_t rate = k_rates[i];
		uint64_t short_cycles = 0;

		/* Exact division means no drift, so the pre-fix formula was
		 * fine for that rate. */
		if (block_length_is_exact(rate))
			continue;
		inexact_rates++;

		for (uint64_t cycle = 1; cycle <= 300; cycle++) {
			const uint64_t cycle_start =
				obs_cycle_start(origin, cycle, rate);
			const uint64_t next_cycle_start =
				obs_cycle_start(origin, cycle + 1, rate);

			if (prefix_timestamp(cycle_start, rate) <
			    next_cycle_start)
				short_cycles++;
		}

		/* On some cycles but not on every cycle: a permanently wrong
		 * offset would be a different, much louder bug. */
		CHECK(short_cycles > 0);
		CHECK(short_cycles < 300);
	}

	CHECK(inexact_rates > 0);
}

/* ---------------------------------------------------------------------- */
/* Lead                                                                    */
/* ---------------------------------------------------------------------- */

static void test_lead_is_the_documented_constant(void)
{
	const uint64_t cycle_start = 1234567890ULL;
	const uint64_t ts = master_mix_ts_source_timestamp(
		cycle_start, BLOCK_FRAMES, 48000);

	CHECK(ts - cycle_start ==
	      master_mix_ts_frames_to_ns(BLOCK_FRAMES, 48000) +
		      MASTER_MIX_SOURCE_LEAD_NS);
}

/* Past 70 ms OBS stops appending our block and starts placing it at a huge
 * offset into the source buffer, so this is a hard limit, not a tuning
 * knob. Compile-time, so a bad value cannot ship. */
_Static_assert(MASTER_MIX_SOURCE_LEAD_NS > 0,
	       "the source lead must be positive");
_Static_assert(MASTER_MIX_SOURCE_LEAD_NS < MASTER_MIX_TS_MAX_LEAD_NS,
	       "the source lead must stay below TS_SMOOTHING_THRESHOLD, "
	       "otherwise OBS leaves the push_back path and grows the input "
	       "buffer until MAX_BUF_SIZE drops the audio");

static void test_lead_stays_below_the_smoothing_threshold(uint32_t sample_rate)
{
	/* Two different differences are compared against
	 * TS_SMOOTHING_THRESHOLD inside obs-source.c, and conflating them is
	 * easy:
	 *
	 *  - "did we drift too far ahead of the cycle?" uses the distance to
	 *    next_cycle_start, which is the lead plus at most 1 ns. Covered
	 *    by the _Static_assert above and by
	 *    test_timestamp_stays_inside_the_window().
	 *
	 *  - "is our submitted timestamp still close enough to what OBS
	 *    expects?" decides whether the smoothing branch is taken at all;
	 *    there the difference is one block, not lead + block. Past the
	 *    threshold OBS calls handle_ts_jump() and resets the source timing
	 *    on every block. One block only exceeds 70 ms below roughly
	 *    14.6 kHz, so this holds for every rate OBS can be configured
	 *    with - but assert it rather than assume it. */
	CHECK(master_mix_ts_frames_to_ns(BLOCK_FRAMES, sample_rate) <
	      MASTER_MIX_TS_MAX_LEAD_NS);
}

/* ---------------------------------------------------------------------- */

int main(void)
{
	test_frames_to_ns_truncates_like_libobs();
	test_frames_to_ns_zero_rate_is_zero();
	test_exact_division_rates_exist();
	test_cycle_length_is_not_constant();

	for (unsigned i = 0; i < sizeof(k_rates) / sizeof(k_rates[0]); i++) {
		test_timestamp_stays_inside_the_window(k_rates[i]);
		test_lead_stays_below_the_smoothing_threshold(k_rates[i]);
	}

	test_prefix_formula_would_have_failed();
	test_lead_is_the_documented_constant();

	printf("%d checks, %d failures\n", g_checks, g_failures);
	return g_failures ? EXIT_FAILURE : EXIT_SUCCESS;
}