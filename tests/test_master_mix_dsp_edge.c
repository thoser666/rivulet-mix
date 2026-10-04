/*
 * Edge case tests for the DSP core (src/master-mix-dsp.c)
 *
 * No OBS dependency - run with CTest.
 *
 * Note: no variable length arrays here on purpose; MSVC's C compiler does
 * not support them, and this suite also builds in the MSVC CI job.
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

#define CHECK(expr)                                                          \
	do {                                                                 \
		g_checks++;                                                  \
		if (!(expr)) {                                               \
			g_failures++;                                        \
			fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__,        \
				__LINE__, #expr);                            \
		}                                                             \
	} while (0)

#define EDGE_FRAMES 4
#define EDGE_CHANNELS 2
#define EDGE_PLANE (EDGE_FRAMES)

static void test_capture_zero_channels(void)
{
	/* Zero channels must be a no-op and leave the destination alone, not
	 * write a single sample. */
	float dst[EDGE_CHANNELS * EDGE_PLANE];
	const float *src[EDGE_CHANNELS] = {NULL, NULL};

	memset(dst, 0xAA, sizeof(dst));

	const float peak = master_mix_dsp_capture(dst, src, 0, EDGE_PLANE);

	CHECK(peak == 0.0f);
	for (size_t i = 0; i < sizeof(dst) / sizeof(float); ++i)
		CHECK(((unsigned char *)&dst[i])[0] == 0xAA);
}

static void test_capture_null_src(void)
{
	/* A NULL plane inside a valid channel count is silence, not a crash,
	 * so a disconnected device cannot take the meter down. */
	float dst[EDGE_CHANNELS * EDGE_PLANE];
	const float *src[EDGE_CHANNELS] = {NULL, NULL};

	memset(dst, 0xAA, sizeof(dst));

	const float peak = master_mix_dsp_capture(dst, src, EDGE_CHANNELS,
						  EDGE_PLANE);

	CHECK(peak == 0.0f);
	for (int c = 0; c < EDGE_CHANNELS; ++c)
		for (size_t f = 0; f < EDGE_PLANE; ++f)
			CHECK(dst[c * EDGE_PLANE + f] == 0.0f);
}

static void test_finalise_null_mixes_nonzero(void)
{
	/* One track expected but no mix buffers at all: the bus must come out
	 * silent with zeroed peaks instead of dereferencing NULL. */
	float bus[EDGE_CHANNELS * EDGE_PLANE];
	float pre_peak = -1.0f, post_peak = -1.0f;

	master_mix_dsp_finalise(bus, NULL, 1, EDGE_CHANNELS, EDGE_PLANE, 1.0f,
				&pre_peak, &post_peak);

	for (size_t i = 0; i < sizeof(bus) / sizeof(float); ++i)
		CHECK(bus[i] == 0.0f);
	CHECK(pre_peak == 0.0f);
	CHECK(post_peak == 0.0f);
}

static void test_gain_clamping(void)
{
	/* Gain above 0 dBFS: the reported pre-peak has to stay unclamped so the
	 * clipping indicator can fire, while the bus itself is limited. */
	float mix[EDGE_CHANNELS * EDGE_PLANE];
	float bus[EDGE_CHANNELS * EDGE_PLANE];
	const float *mixes[1];
	float pre_peak = -1.0f, post_peak = -1.0f;

	for (size_t i = 0; i < sizeof(mix) / sizeof(float); ++i)
		mix[i] = 2.0f;
	mixes[0] = mix;

	master_mix_dsp_finalise(bus, mixes, 1, EDGE_CHANNELS, EDGE_PLANE, 1.5f,
				&pre_peak, &post_peak);

	for (size_t i = 0; i < sizeof(bus) / sizeof(float); ++i)
		CHECK(bus[i] == 1.0f);
	CHECK(pre_peak == 2.0f);
	CHECK(post_peak == 1.0f);
}

static void test_zero_frames_is_silence(void)
{
	/* A zero-length block must not read or write anything. */
	float bus[EDGE_CHANNELS * EDGE_PLANE];
	float pre_peak = -1.0f, post_peak = -1.0f;

	memset(bus, 0xAA, sizeof(bus));

	master_mix_dsp_finalise(bus, NULL, 0, EDGE_CHANNELS, 0, 1.0f, &pre_peak,
				&post_peak);

	CHECK(pre_peak == 0.0f);
	CHECK(post_peak == 0.0f);
}

int main(void)
{
	test_capture_zero_channels();
	test_capture_null_src();
	test_finalise_null_mixes_nonzero();
	test_gain_clamping();
	test_zero_frames_is_silence();

	printf("%d checks, %d failures\n", g_checks, g_failures);
	return g_failures ? EXIT_FAILURE : EXIT_SUCCESS;
}