/*
 * Unit tests for the cough / privacy dip stage.
 *
 * Copyright (C) 2026 Steffen Brumm
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

#include "master-mix-dip.h"

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond)                                                          \
	do {                                                                 \
		g_checks++;                                                  \
		if (!(cond)) {                                               \
			g_failures++;                                        \
			fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__,       \
				__LINE__, #cond);                            \
		}                                                            \
	} while (0)

#define CHECK_NEAR(a, b, eps)                                                \
	do {                                                                 \
		g_checks++;                                                  \
		const double _a = (a);                                       \
		const double _b = (b);                                       \
		if (fabs(_a - _b) > (eps)) {                                 \
			g_failures++;                                        \
			fprintf(stderr, "FAIL %s:%d: |%g - %g| > %g\n",     \
				__FILE__, __LINE__, _a, _b, (double)(eps));  \
		}                                                            \
	} while (0)

/* Fills a mono bus with @p value and processes @p frames in small blocks,
 * returning the largest sample-to-sample jump of the output. */
static void toggle_privacy(struct master_mix_dip *dip)
{
	master_mix_dip_set_privacy(dip, !master_mix_dip_is_privacy(dip));
}

static float run_blocks(struct master_mix_dip *dip, float value,
			unsigned blocks, unsigned frames, float *last_out)
{
	float previous = master_mix_dip_current(dip) * value;
	float max_step = 0.0f;
	float out[64];
	for (unsigned b = 0; b < blocks; b++) {
		for (unsigned f = 0; f < frames; f++)
			out[f] = value;
		master_mix_dip_process(dip, out, 1, frames);
		for (unsigned f = 0; f < frames; f++) {
			const float step = fabsf(out[f] - previous);
			if (step > max_step)
				max_step = step;
			previous = out[f];
		}
		if (last_out)
			*last_out = out[frames - 1];
	}
	return max_step;
}

static void test_level_and_fade_clamps(void)
{
	CHECK(master_mix_dip_clamp_fade_ms(80.0f) == 80.0f);
	CHECK(master_mix_dip_clamp_fade_ms(5.0f) ==
	      MASTER_MIX_DIP_MIN_FADE_MS);
	CHECK(master_mix_dip_clamp_fade_ms(9999.0f) ==
	      MASTER_MIX_DIP_MAX_FADE_MS);
	CHECK(master_mix_dip_clamp_fade_ms(0.0f) ==
	      MASTER_MIX_DIP_DEFAULT_FADE_MS);
	CHECK(master_mix_dip_clamp_fade_ms(-3.0f) ==
	      MASTER_MIX_DIP_DEFAULT_FADE_MS);
	CHECK(master_mix_dip_clamp_fade_ms(NAN) ==
	      MASTER_MIX_DIP_DEFAULT_FADE_MS);

	CHECK_NEAR(master_mix_dip_gain_from_level(-20.0f, false), 0.1, 1e-6);
	CHECK(master_mix_dip_gain_from_level(-20.0f, true) == 0.0f);
	CHECK_NEAR(master_mix_dip_gain_from_level(-1000.0f, false), 0.001,
		   1e-7);
	CHECK(master_mix_dip_gain_from_level(6.0f, false) == 1.0f);
	CHECK_NEAR(master_mix_dip_gain_from_level(NAN, false), 0.1, 1e-6);
}

static void test_init_starts_undipped(void)
{
	struct master_mix_dip dip;
	master_mix_dip_init(&dip, 0, 80.0f); /* rate 0 falls back to 48 kHz */
	CHECK(dip.sample_rate == 48000);
	CHECK(dip.ramp.ramp_samples == 3840);
	CHECK(dip.ramp.current == 1.0f);
	CHECK(dip.ramp.target == 1.0f);
	CHECK(!master_mix_dip_down(&dip));
	CHECK(!master_mix_dip_is_privacy(&dip));
	CHECK(master_mix_dip_current(&dip) == 1.0f);
	CHECK(master_mix_dip_target(&dip) == 1.0f);
	/* Unity pass-through leaves the bus untouched. */
	float bus[4] = {0.25f, -0.5f, 0.75f, -1.0f};
	master_mix_dip_process(&dip, bus, 1, 4);
	CHECK(bus[0] == 0.25f && bus[1] == -0.5f && bus[2] == 0.75f &&
	      bus[3] == -1.0f);
}

static void test_privacy_latch_and_repeated_toggles(void)
{
	struct master_mix_dip dip;
	master_mix_dip_init(&dip, 48000, 80.0f);

	toggle_privacy(&dip);
	CHECK(master_mix_dip_down(&dip));
	CHECK(master_mix_dip_is_privacy(&dip));
	CHECK_NEAR(master_mix_dip_target(&dip), 0.1, 1e-6);

	/* Full fade reaches the exact dip gain, not an approximation. */
	float out = 0.0f;
	float step = run_blocks(&dip, 1.0f, 60, 64, &out);
	CHECK(master_mix_dip_current(&dip) == 0.1f);
	CHECK(out == 0.1f);
	/* 3840 samples, 0.9 total change: each sample moves by about
	 * 0.9/3840 (float accumulation adds a tiny final correction). The limit
	 * of 0.001 per sample is far below an audible click. */
	CHECK(step > 0.0f);
	CHECK(step <= 0.001f);

	/* Latching stays down across blocks and a released cough flag. */
	master_mix_dip_set_held(&dip, true);
	master_mix_dip_set_held(&dip, false);
	CHECK(master_mix_dip_down(&dip));
	run_blocks(&dip, 1.0f, 4, 64, &out);
	CHECK_NEAR(out, 0.1, 1e-6);

	/* Repeated toggles during a fade continue from the current gain: no
	 * jump, monotonically moving toward the new target. */
	toggle_privacy(&dip); /* release */
	CHECK(!master_mix_dip_down(&dip));
	run_blocks(&dip, 1.0f, 20, 64, &out); /* 1280 of 3840 samples */
	const float mid = master_mix_dip_current(&dip);
	CHECK(mid > 0.1f && mid < 1.0f);
	toggle_privacy(&dip); /* down again mid fade-out */
	CHECK(master_mix_dip_down(&dip));
	CHECK(master_mix_dip_current(&dip) == mid);
	run_blocks(&dip, 1.0f, 80, 64, &out);
	CHECK(master_mix_dip_current(&dip) == 0.1f);
	CHECK(out == 0.1f);
	toggle_privacy(&dip); /* off again mid... at end */
	CHECK(master_mix_dip_current(&dip) == 0.1f);
	run_blocks(&dip, 1.0f, 80, 64, &out);
	CHECK(master_mix_dip_current(&dip) == 1.0f);
	CHECK(out == 1.0f);
	CHECK(!master_mix_dip_down(&dip));
}

static void test_hold_release_during_fade(void)
{
	struct master_mix_dip dip;
	master_mix_dip_init(&dip, 48000, 80.0f);

	/* Hold: ramps down, never cuts in one sample. */
	master_mix_dip_set_held(&dip, true);
	CHECK(master_mix_dip_down(&dip));
	CHECK(!master_mix_dip_is_privacy(&dip));
	float out = 0.0f;
	float step = run_blocks(&dip, 1.0f, 10, 64, &out); /* 640 samples */
	const float expected = 0.9f / 3840.0f;
	CHECK(step > 0.0f);
	CHECK(step <= expected + 1e-6f);
	CHECK(out > 0.1f && out < 1.0f);
	const float mid = master_mix_dip_current(&dip);

	/* Release in the middle of the fade: no jump on the transition, the
	 * ramp returns smoothly and lands exactly on the old unity gain. */
	master_mix_dip_set_held(&dip, false);
	CHECK(!master_mix_dip_down(&dip));
	CHECK(master_mix_dip_current(&dip) == mid);
	CHECK(master_mix_dip_target(&dip) == 1.0f);
	step = run_blocks(&dip, 1.0f, 60, 64, &out);
	CHECK(master_mix_dip_current(&dip) == 1.0f);
	CHECK(out == 1.0f);
	CHECK(step > 0.0f);
	CHECK(step <= 0.001f);

	/* Hold that is set and released before any block still ramps from
	 * unity (no lingering target). */
	master_mix_dip_set_held(&dip, true);
	master_mix_dip_set_held(&dip, false);
	CHECK(master_mix_dip_target(&dip) == 1.0f);
	run_blocks(&dip, 1.0f, 1, 64, &out);
	CHECK(out == 1.0f);
}

static void test_full_mute_reaches_exact_zero_and_back(void)
{
	struct master_mix_dip dip;
	master_mix_dip_init(&dip, 48000, 50.0f);
	CHECK(dip.ramp.ramp_samples == 2400);
	master_mix_dip_set_level(&dip, -20.0f, true);
	CHECK(master_mix_dip_target(&dip) == 1.0f);
	master_mix_dip_set_privacy(&dip, true);
	CHECK(master_mix_dip_target(&dip) == 0.0f);
	float out = 1.0f;
	float step = run_blocks(&dip, 0.8f, 50, 64, &out);
	CHECK(master_mix_dip_current(&dip) == 0.0f);
	CHECK(out == 0.0f);
	/* Full mute ramps to zero instead of cutting in one sample. */
	CHECK(step > 0.0f);
	CHECK(step <= 0.001f);

	master_mix_dip_set_privacy(&dip, false);
	step = run_blocks(&dip, 0.8f, 50, 64, &out);
	CHECK(master_mix_dip_current(&dip) == 1.0f);
	CHECK(out == 0.8f);
	CHECK(step > 0.0f);
}

static void test_level_change_while_down_and_fade_change(void)
{
	struct master_mix_dip dip;
	master_mix_dip_init(&dip, 48000, 80.0f);
	master_mix_dip_set_privacy(&dip, true);
	float out = 0.0f;
	run_blocks(&dip, 1.0f, 30, 64, &out); /* halfway down */
	const float mid = master_mix_dip_current(&dip);
	CHECK(mid > 0.1f && mid < 1.0f);

	/* Changing the level retargets the running ramp from the current gain
	 * without a jump. */
	master_mix_dip_set_level(&dip, -40.0f, false);
	CHECK(master_mix_dip_current(&dip) == mid);
	CHECK_NEAR(master_mix_dip_target(&dip), 0.01, 1e-5);
	run_blocks(&dip, 1.0f, 80, 64, &out);
	CHECK_NEAR(out, 0.01, 1e-5);

	/* Changing the fade time mid-fade keeps the current gain and makes
	 * the remaining ramp shorter. */
	master_mix_dip_set_privacy(&dip, false);
	run_blocks(&dip, 1.0f, 10, 64, &out);
	const float before = master_mix_dip_current(&dip);
	master_mix_dip_set_fade_ms(&dip, 20.0f);
	CHECK(dip.ramp.ramp_samples == 960);
	CHECK(master_mix_dip_current(&dip) == before);
	/* 20 ms at 48 kHz; 960 samples finish the release. */
	run_blocks(&dip, 1.0f, 16, 64, &out);
	CHECK(master_mix_dip_current(&dip) == 1.0f);
	CHECK(out == 1.0f);

	/* Out-of-range fade values are clamped; NaN uses the default. */
	master_mix_dip_set_fade_ms(&dip, 1.0f);
	CHECK(dip.ramp.ramp_samples == 960);
	master_mix_dip_set_fade_ms(&dip, 9999.0f);
	CHECK(dip.ramp.ramp_samples == 24000);
	master_mix_dip_set_fade_ms(&dip, NAN);
	CHECK(dip.ramp.ramp_samples == 3840);
}

static void test_stereo_linked_and_bad_arguments(void)
{
	struct master_mix_dip dip;
	master_mix_dip_init(&dip, 48000, 80.0f);
	master_mix_dip_set_level(&dip, -20.0f, false);
	master_mix_dip_set_privacy(&dip, true);
	/* One frame, two channels: both channels get the same gain. */
	float bus[2] = {1.0f, 0.5f};
	master_mix_dip_process(&dip, bus, 2, 1);
	CHECK_NEAR(bus[0] / bus[1], 2.0, 1e-4);

	/* NULL and empty arguments are safe. */
	bus[0] = 1.0f;
	bus[1] = 0.5f;
	master_mix_dip_init(NULL, 48000, 80.0f);
	master_mix_dip_set_held(NULL, true);
	master_mix_dip_set_privacy(NULL, true);
	master_mix_dip_set_level(NULL, -20.0f, false);
	master_mix_dip_set_fade_ms(NULL, 80.0f);
	CHECK(!master_mix_dip_down(NULL));
	CHECK(!master_mix_dip_is_privacy(NULL));
	CHECK(master_mix_dip_current(NULL) == 1.0f);
	CHECK(master_mix_dip_target(NULL) == 1.0f);
	master_mix_dip_process(NULL, bus, 2, 1);
	master_mix_dip_process(&dip, NULL, 2, 1);
	master_mix_dip_process(&dip, bus, 0, 1);
	master_mix_dip_process(&dip, bus, 2, 0);
	CHECK(bus[0] == 1.0f && bus[1] == 0.5f);
}

int main(void)
{
	test_level_and_fade_clamps();
	test_init_starts_undipped();
	test_privacy_latch_and_repeated_toggles();
	test_hold_release_during_fade();
	test_full_mute_reaches_exact_zero_and_back();
	test_level_change_while_down_and_fade_change();
	test_stereo_linked_and_bad_arguments();

	if (g_failures) {
		fprintf(stderr, "%d of %d checks failed\n", g_failures, g_checks);
		return 1;
	}
	printf("dip: %d checks passed\n", g_checks);
	return 0;
}
