/*
 * Unit tests for the recorder's single-producer/single-consumer ring buffer
 * (src/master-mix-ring.c)
 *
 * Pure data, no OBS dependency - run with CTest.
 *
 * Copyright (C) 2026 Steffen Brumm
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "master-mix-ring.h"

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
			fprintf(stderr,                                      \
				"FAIL %s:%d: |%g - %g| > %g\n", __FILE__,    \
				__LINE__, _a, _b, (double)(eps));            \
		}                                                            \
	} while (0)

static void test_init_validation(void)
{
	struct master_mix_ring ring;
	float plane[2] = {0.0f, 0.0f};
	const float *planes[1] = {plane};

	CHECK(!master_mix_ring_init(NULL, 2, 8));
	CHECK(!master_mix_ring_init(&ring, 0, 8));
	CHECK(!master_mix_ring_init(&ring, MASTER_MIX_RING_MAX_CHANNELS + 1, 8));
	CHECK(!master_mix_ring_init(&ring, 2, 0));
	CHECK(!master_mix_ring_init(&ring, 2, 1));
	CHECK(!master_mix_ring_init(&ring, 2, 6));
	CHECK(!master_mix_ring_init(&ring, 2, 3));
	CHECK(ring.samples == NULL);

	CHECK(master_mix_ring_init(&ring, 1, 2));
	CHECK(ring.samples != NULL);
	CHECK(master_mix_ring_available(&ring) == 0);
	CHECK(master_mix_ring_read(&ring, NULL, 1) == 0);
	CHECK(master_mix_ring_push_planar(&ring, NULL, 1) == 0);
	CHECK(master_mix_ring_push_planar(&ring, planes, 0) == 0);
	CHECK(master_mix_ring_read(&ring, plane, 0) == 0);
	CHECK(master_mix_ring_dropped_frames(&ring) == 0);
	master_mix_ring_free(&ring);
	master_mix_ring_free(&ring);
	master_mix_ring_free(NULL);

	CHECK(master_mix_ring_available(NULL) == 0);
	CHECK(master_mix_ring_dropped_frames(NULL) == 0);
	CHECK(master_mix_ring_push_planar(NULL, planes, 1) == 0);
	CHECK(master_mix_ring_read(NULL, plane, 1) == 0);
}

static void test_stereo_interleaving_and_blocks(void)
{
	struct master_mix_ring ring;
	CHECK(master_mix_ring_init(&ring, 2, 8));

	const float left[3] = {0.125f, 0.25f, 0.375f};
	const float right[3] = {-0.125f, -0.25f, -0.375f};
	const float *planes[2] = {left, right};

	/* A short block. */
	CHECK(master_mix_ring_push_planar(&ring, planes, 3) == 3);
	CHECK(master_mix_ring_available(&ring) == 3);

	/* A longer block with both channels, read in two pieces. */
	float big_left[5] = {1.0f, 2.0f, 3.0f, 4.0f, 5.0f};
	float big_right[5] = {-1.0f, -2.0f, -3.0f, -4.0f, -5.0f};
	const float *big_planes[2] = {big_left, big_right};
	CHECK(master_mix_ring_push_planar(&ring, big_planes, 5) == 5);
	CHECK(master_mix_ring_available(&ring) == 8);

	float out[16];
	CHECK(master_mix_ring_read(&ring, out, 2) == 2);
	CHECK_NEAR(out[0], 0.125, 1e-6);
	CHECK_NEAR(out[1], -0.125, 1e-6);
	CHECK_NEAR(out[2], 0.25, 1e-6);
	CHECK_NEAR(out[3], -0.25, 1e-6);

	/* Read eight frames into an oversized buffer: only the available
	 * six come back, in order. */
	CHECK(master_mix_ring_read(&ring, out, 8) == 6);
	CHECK_NEAR(out[0], 0.375, 1e-6);
	CHECK_NEAR(out[1], -0.375, 1e-6);
	CHECK_NEAR(out[2], 1.0, 1e-6);
	CHECK_NEAR(out[3], -1.0, 1e-6);
	CHECK_NEAR(out[10], 5.0, 1e-6);
	CHECK_NEAR(out[11], -5.0, 1e-6);
	CHECK(master_mix_ring_available(&ring) == 0);
	CHECK(master_mix_ring_read(&ring, out, 8) == 0);
	CHECK(master_mix_ring_dropped_frames(&ring) == 0);

	master_mix_ring_free(&ring);
}

static void test_overflow_drops_and_counts(void)
{
	struct master_mix_ring ring;
	CHECK(master_mix_ring_init(&ring, 1, 4));

	float block[10];
	for (int i = 0; i < 10; i++)
		block[i] = (float)i;
	const float *block_planes[1] = {block};

	/* A block larger than the whole ring: the first four frames fit, the
	 * rest is dropped instead of blocking or overwriting unread data. */
	CHECK(master_mix_ring_push_planar(&ring, block_planes, 10) == 4);
	CHECK(master_mix_ring_available(&ring) == 4);
	CHECK(master_mix_ring_dropped_frames(&ring) == 6);

	/* Full: another push accepts nothing and counts the drop. */
	CHECK(master_mix_ring_push_planar(&ring, block_planes, 3) == 0);
	CHECK(master_mix_ring_dropped_frames(&ring) == 9);

	float out[10];
	CHECK(master_mix_ring_read(&ring, out, 10) == 4);
	for (int i = 0; i < 4; i++)
		CHECK_NEAR(out[i], (double)i, 1e-6);
	CHECK(master_mix_ring_available(&ring) == 0);

	/* Space again: a partial push takes what fits and counts the rest. */
	CHECK(master_mix_ring_push_planar(&ring, block_planes, 7) == 4);
	CHECK(master_mix_ring_dropped_frames(&ring) == 12);
	CHECK(master_mix_ring_read(&ring, out, 4) == 4);
	CHECK_NEAR(out[3], 3.0, 1e-6);

	master_mix_ring_free(&ring);
}

static void test_wraparound_many_small_blocks(void)
{
	struct master_mix_ring ring;
	CHECK(master_mix_ring_init(&ring, 1, 4));

	float out[4];
	for (int i = 0; i < 20; i++) {
		float in[3];
		for (int j = 0; j < 3; j++)
			in[j] = (float)(i * 3 + j);
		const float *planes[1] = {in};
		CHECK(master_mix_ring_push_planar(&ring, planes, 3) == 3);
		CHECK(master_mix_ring_read(&ring, out, 3) == 3);
		for (int j = 0; j < 3; j++)
			CHECK_NEAR(out[j], (double)(i * 3 + j), 1e-6);
	}
	CHECK(master_mix_ring_available(&ring) == 0);
	CHECK(master_mix_ring_dropped_frames(&ring) == 0);
	master_mix_ring_free(&ring);
}

static void test_missing_plane_is_silence(void)
{
	struct master_mix_ring ring;
	CHECK(master_mix_ring_init(&ring, 2, 4));

	const float left[2] = {0.5f, 0.75f};
	const float *planes[2] = {left, NULL};
	CHECK(master_mix_ring_push_planar(&ring, planes, 2) == 2);

	float out[4] = {9.0f, 9.0f, 9.0f, 9.0f};
	CHECK(master_mix_ring_read(&ring, out, 2) == 2);
	CHECK_NEAR(out[0], 0.5, 1e-6);
	CHECK_NEAR(out[1], 0.0, 1e-6);
	CHECK_NEAR(out[2], 0.75, 1e-6);
	CHECK_NEAR(out[3], 0.0, 1e-6);

	master_mix_ring_free(&ring);
}

int main(void)
{
	test_init_validation();
	test_stereo_interleaving_and_blocks();
	test_overflow_drops_and_counts();
	test_wraparound_many_small_blocks();
	test_missing_plane_is_silence();

	if (g_failures) {
		fprintf(stderr, "%d of %d checks failed\n", g_failures,
			g_checks);
		return 1;
	}
	printf("ring: %d checks passed\n", g_checks);
	return 0;
}
