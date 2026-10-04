/*
 * Unit tests for the DSP core (src/master-mix-dsp.c)
 *
 * Pure signal processing, no OBS dependency - run with CTest.
 *
 * Copyright (C) 2026
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "master-mix-dsp.h"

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

#define CHECK_NEAR(a, b, eps)                                                \
	do {                                                                 \
		g_checks++;                                                  \
		const double _a = (a);                                        \
		const double _b = (b);                                        \
		if (fabs(_a - _b) > (eps)) {                                  \
			g_failures++;                                         \
			fprintf(stderr,                                       \
				"FAIL %s:%d: |%g - %g| > %g\n", __FILE__,    \
				__LINE__, _a, _b, (double)(eps));             \
		}                                                             \
	} while (0)

/* ---------------------------------------------------------------------- */
/* master_mix_dsp_capture                                                  */
/* ---------------------------------------------------------------------- */

static void test_capture_basic(void)
{
	/* Two channels, four frames: stereo float planar copy. */
	const float ch0[4] = {0.1f, -0.5f, 0.2f, 0.0f};
	const float ch1[4] = {0.8f, -0.9f, 0.3f, 0.4f};
	const float *planes[2] = {ch0, ch1};
	float dst[8];
	memset(dst, 0x7f, sizeof(dst)); /* poison */

	const float peak = master_mix_dsp_capture(dst, planes, 2, 4);

	CHECK_NEAR(peak, 0.9f, 1e-6);
	CHECK(dst[0] == 0.1f && dst[1] == -0.5f && dst[2] == 0.2f &&
	      dst[3] == 0.0f);
	CHECK(dst[4] == 0.8f && dst[5] == -0.9f && dst[6] == 0.3f &&
	      dst[7] == 0.4f);
}

static void test_capture_null_plane_is_silence(void)
{
	const float ch0[3] = {1.0f, -1.0f, 0.5f};
	const float *planes[2] = {ch0, NULL};
	float dst[6];
	memset(dst, 0x7f, sizeof(dst));

	const float peak = master_mix_dsp_capture(dst, planes, 2, 3);

	CHECK_NEAR(peak, 1.0f, 1e-6);
	CHECK(dst[3] == 0.0f && dst[4] == 0.0f && dst[5] == 0.0f);
}

static void test_capture_peak_is_max_abs(void)
{
	const float ch0[3] = {-0.25f, 0.125f, -0.5f};
	const float *planes[1] = {ch0};
	float dst[3];

	CHECK_NEAR(master_mix_dsp_capture(dst, planes, 1, 3), 0.5f, 1e-6);
}

/* ---------------------------------------------------------------------- */
/* master_mix_dsp_finalise                                                 */
/* ---------------------------------------------------------------------- */

static void test_finalise_sum_and_clamp(void)
{
	/* Two tracks, one channel, four frames. Track 0 = 0.8, track 1 =
	 * 0.8 -> sum 1.6, clamped to 1.0 at unity gain. */
	const float t0[4] = {0.8f, -0.4f, 0.1f, 0.0f};
	const float t1[4] = {0.8f, -0.4f, 0.2f, 0.0f};
	const float *mixes[2] = {t0, t1};
	float bus[4];
	float pre = 0.0f, post = 0.0f;

	master_mix_dsp_finalise(bus, mixes, 2, 1, 4, 1.0f, &pre, &post);

	CHECK_NEAR(pre, 1.6f, 1e-6);   /* unclamped real mix */
	CHECK_NEAR(post, 1.0f, 1e-6);  /* clamped for the bus */
	CHECK_NEAR(bus[0], 1.0f, 1e-6);
	CHECK_NEAR(bus[1], -0.8f, 1e-6);
	CHECK_NEAR(bus[2], 0.3f, 1e-6);
	CHECK_NEAR(bus[3], 0.0f, 1e-6);
}

static void test_finalise_gain(void)
{
	/* Gain 0.5 halves every sample; pre-peak stays unclamped. */
	const float t0[2] = {1.0f, -0.5f};
	const float *mixes[1] = {t0};
	float bus[2];
	float pre = 0.0f, post = 0.0f;

	master_mix_dsp_finalise(bus, mixes, 1, 1, 2, 0.5f, &pre, &post);

	CHECK_NEAR(pre, 1.0f, 1e-6);
	CHECK_NEAR(post, 0.5f, 1e-6);
	CHECK_NEAR(bus[0], 0.5f, 1e-6);
	CHECK_NEAR(bus[1], -0.25f, 1e-6);
}

static void test_finalise_mute(void)
{
	const float t0[2] = {0.9f, -0.9f};
	const float *mixes[1] = {t0};
	float bus[2];
	float pre = 0.0f, post = 0.0f;

	master_mix_dsp_finalise(bus, mixes, 1, 1, 2, 0.0f, &pre, &post);

	CHECK_NEAR(pre, 0.9f, 1e-6);
	CHECK_NEAR(post, 0.0f, 1e-6);
	CHECK(bus[0] == 0.0f && bus[1] == 0.0f);
}

static void test_finalise_multichannel(void)
{
	/* Two channels, one track: per-channel layout must be planar. */
	const float t0[4] = {0.1f, 0.2f, 0.3f, 0.4f};
	const float *mixes[1] = {t0};
	float bus[4];
	float pre = 0.0f, post = 0.0f;

	master_mix_dsp_finalise(bus, mixes, 1, 2, 2, 1.0f, &pre, &post);

	CHECK_NEAR(pre, 0.4f, 1e-6);
	CHECK(bus[0] == 0.1f && bus[1] == 0.2f); /* ch 0 */
	CHECK(bus[2] == 0.3f && bus[3] == 0.4f); /* ch 1 */
}

static void test_finalise_no_mixes_is_silence(void)
{
	float bus[2] = {1.0f, 1.0f};
	float pre = 0.0f, post = 0.0f;

	master_mix_dsp_finalise(bus, NULL, 0, 1, 2, 1.0f, &pre, &post);

	CHECK(bus[0] == 0.0f && bus[1] == 0.0f);
	CHECK_NEAR(pre, 0.0f, 1e-6);
	CHECK_NEAR(post, 0.0f, 1e-6);
}

/* ---------------------------------------------------------------------- */
/* master_mix_dsp_peak_hold                                                */
/* ---------------------------------------------------------------------- */

static void test_peak_hold_rise_and_decay(void)
{
	float hold = 0.0f;

	hold = master_mix_dsp_peak_hold(0.5f, hold);
	CHECK_NEAR(hold, 0.5f, 1e-6);

	/* New higher peak replaces the hold instantly. */
	hold = master_mix_dsp_peak_hold(0.8f, hold);
	CHECK_NEAR(hold, 0.8f, 1e-6);

	/* Lower peak: exponential decay, 1 % per call. */
	hold = master_mix_dsp_peak_hold(0.0f, hold);
	CHECK_NEAR(hold, 0.8f * 0.99f, 1e-6);
	hold = master_mix_dsp_peak_hold(0.0f, hold);
	CHECK_NEAR(hold, 0.8f * 0.99f * 0.99f, 1e-6);
}

static void test_peak_hold_equal_peak_no_decay(void)
{
	CHECK_NEAR(master_mix_dsp_peak_hold(0.3f, 0.3f), 0.3f, 1e-6);
}

/* ---------------------------------------------------------------------- */

int main(void)
{
	test_capture_basic();
	test_capture_null_plane_is_silence();
	test_capture_peak_is_max_abs();
	test_finalise_sum_and_clamp();
	test_finalise_gain();
	test_finalise_mute();
	test_finalise_multichannel();
	test_finalise_no_mixes_is_silence();
	test_peak_hold_rise_and_decay();
	test_peak_hold_equal_peak_no_decay();

	printf("%d checks, %d failures\n", g_checks, g_failures);
	return g_failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
