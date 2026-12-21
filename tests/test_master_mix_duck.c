/*
 * Unit tests for the auto-ducking envelope (src/master-mix-duck.c)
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

#include "master-mix-duck.h"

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

static float full_duck_gain(float amount_db)
{
	return powf(10.0f, -amount_db / 20.0f);
}

static void test_quiet_trigger_is_idle(void)
{
	struct master_mix_duck d;
	master_mix_duck_init(&d, MASTER_MIX_DUCK_DEFAULT_AMOUNT_DB,
			     MASTER_MIX_DUCK_DEFAULT_ATTACK_MS,
			     MASTER_MIX_DUCK_DEFAULT_RELEASE_MS, 48000);

	/* At and below the threshold nothing is ducked. */
	CHECK_NEAR(master_mix_duck_process(&d, 0.0f, 1024), 1.0f, 1e-6);
	CHECK_NEAR(master_mix_duck_process(
			   &d, MASTER_MIX_DUCK_TRIGGER_THRESHOLD, 4096),
		   1.0f, 1e-6);
	CHECK_NEAR(d.envelope, 0.0f, 1e-9);
}

static void test_sustained_trigger_settles(void)
{
	struct master_mix_duck d;
	master_mix_duck_init(&d, MASTER_MIX_DUCK_DEFAULT_AMOUNT_DB,
			     MASTER_MIX_DUCK_DEFAULT_ATTACK_MS,
			     MASTER_MIX_DUCK_DEFAULT_RELEASE_MS, 48000);

	/* ~180 ms of a loud block: five attack time constants have passed, so
	 * the gain is within 1 % of the full reduction. */
	const float want = full_duck_gain(MASTER_MIX_DUCK_DEFAULT_AMOUNT_DB);
	float gain = 1.0f;
	for (int block = 0; block < 180; block++)
		gain = master_mix_duck_process(&d, 0.5f, 48);

	CHECK_NEAR(gain, want, want * 0.01);
	CHECK(gain < 0.30f && gain > 0.20f); /* 12 dB is ~0.251 */
	CHECK_NEAR(d.envelope, 1.0f, 0.01);
}

static void test_release_returns_to_unity(void)
{
	struct master_mix_duck d;
	master_mix_duck_init(&d, 12.0f, 20.0f, 300.0f, 48000);

	/* Drive into full ducking first. */
	for (int block = 0; block < 100; block++)
		master_mix_duck_process(&d, 0.8f, 480);
	CHECK_NEAR(d.envelope, 1.0f, 0.01);

	/* A few release time constants (1.5 s, 5 x 300 ms) put the gain back
	 * near unity. */
	float gain = 0.0f;
	for (int block = 0; block < 150; block++)
		gain = master_mix_duck_process(&d, 0.0f, 480);

	CHECK_NEAR(gain, 1.0f, 0.02);
	CHECK(d.envelope < 0.02f);
}

static void test_amounts_differ(void)
{
	struct master_mix_duck a, b;
	master_mix_duck_init(&a, 6.0f, 10.0f, 200.0f, 48000);
	master_mix_duck_init(&b, 24.0f, 10.0f, 200.0f, 48000);

	for (int block = 0; block < 120; block++) {
		master_mix_duck_process(&a, 0.5f, 480);
		master_mix_duck_process(&b, 0.5f, 480);
	}

	const float gain_a =
		master_mix_duck_process(&a, 0.5f, 0); /* no advance */
	const float gain_b =
		master_mix_duck_process(&b, 0.5f, 0);
	CHECK_NEAR(gain_a, full_duck_gain(6.0f), 0.001);
	CHECK_NEAR(gain_b, full_duck_gain(24.0f), 0.001);
	CHECK(gain_b < gain_a);
}

static void test_zero_amount_never_ducks(void)
{
	struct master_mix_duck d;
	master_mix_duck_init(&d, 0.0f, 20.0f, 300.0f, 48000);
	for (int block = 0; block < 100; block++)
		CHECK_NEAR(master_mix_duck_process(&d, 0.9f, 480), 1.0f,
			   1e-6);
	CHECK(d.envelope > 0.99f);
}

static void test_out_of_range_and_nan_fall_back(void)
{
	struct master_mix_duck d;
	master_mix_duck_init(&d, 99.0f, 0.0f, -5.0f, 0);
	CHECK_NEAR(d.amount_db, MASTER_MIX_DUCK_DEFAULT_AMOUNT_DB, 1e-6);
	CHECK_NEAR(d.attack_ms, MASTER_MIX_DUCK_DEFAULT_ATTACK_MS, 1e-6);
	CHECK_NEAR(d.release_ms, MASTER_MIX_DUCK_DEFAULT_RELEASE_MS, 1e-6);
	CHECK(d.sample_rate == 48000);
	CHECK(d.attack > 0.0f && d.attack <= 1.0f);
	CHECK(d.release > 0.0f && d.release <= 1.0f);

	const float nan = NAN;
	master_mix_duck_init(&d, nan, nan, nan, 44100);
	CHECK_NEAR(d.amount_db, MASTER_MIX_DUCK_DEFAULT_AMOUNT_DB, 1e-6);
	CHECK_NEAR(d.attack_ms, MASTER_MIX_DUCK_DEFAULT_ATTACK_MS, 1e-6);
	CHECK_NEAR(d.release_ms, MASTER_MIX_DUCK_DEFAULT_RELEASE_MS, 1e-6);
	CHECK(d.sample_rate == 44100);

	/* Amount above the limit is clamped to 30 dB? No: the contract says
	 * out-of-range falls back to the default. */
	master_mix_duck_init(&d, 30.0f, 100.0f, 2000.0f, 48000);
	CHECK_NEAR(d.amount_db, 30.0f, 1e-6);
	CHECK_NEAR(d.attack_ms, 100.0f, 1e-6);
	CHECK_NEAR(d.release_ms, 2000.0f, 1e-6);
}

static void test_reset_and_nulls(void)
{
	struct master_mix_duck d;
	master_mix_duck_init(&d, 12.0f, 20.0f, 300.0f, 48000);
	master_mix_duck_process(&d, 0.5f, 4800);
	CHECK(d.envelope > 0.5f);
	master_mix_duck_reset(&d);
	CHECK_NEAR(d.envelope, 0.0f, 1e-9);
	CHECK_NEAR(master_mix_duck_process(&d, 0.5f, 0), 1.0f, 1e-6);

	master_mix_duck_reset(NULL);
	CHECK_NEAR(master_mix_duck_process(NULL, 0.5f, 100), 1.0f, 1e-6);
}

static void test_odd_frame_sizes_match(void)
{
	/* Many small and odd blocks must not drift from one large block. */
	struct master_mix_duck small, large;
	master_mix_duck_init(&small, 12.0f, 20.0f, 300.0f, 48000);
	master_mix_duck_init(&large, 12.0f, 20.0f, 300.0f, 48000);

	const size_t total = 4800;
	const size_t chunks[] = {1, 7, 13, 64, 255, 511};
	size_t done = 0;
	size_t i = 0;
	while (done < total) {
		size_t n = chunks[i % (sizeof(chunks) / sizeof(chunks[0]))];
		if (n > total - done)
			n = total - done;
		master_mix_duck_process(&small, 0.4f, n);
		done += n;
		i++;
	}
	master_mix_duck_process(&large, 0.4f, total);

	CHECK_NEAR(small.envelope, large.envelope, 1e-5);
	/* frames == 0 reports the current gain. */
	CHECK_NEAR(master_mix_duck_process(&small, 0.0f, 0),
		   powf(10.0f, -(12.0f * small.envelope) / 20.0f), 1e-6);
}

static void test_nan_trigger_is_inactive(void)
{
	struct master_mix_duck d;
	master_mix_duck_init(&d, 12.0f, 20.0f, 300.0f, 48000);
	const float nan = NAN;
	CHECK_NEAR(master_mix_duck_process(&d, nan, 480), 1.0f, 1e-6);
	CHECK_NEAR(d.envelope, 0.0f, 1e-9);
}

int main(void)
{
	test_quiet_trigger_is_idle();
	test_sustained_trigger_settles();
	test_release_returns_to_unity();
	test_amounts_differ();
	test_zero_amount_never_ducks();
	test_out_of_range_and_nan_fall_back();
	test_reset_and_nulls();
	test_odd_frame_sizes_match();
	test_nan_trigger_is_inactive();

	if (g_failures) {
		fprintf(stderr, "%d of %d checks failed\n", g_failures,
			g_checks);
		return 1;
	}
	printf("ok: %d duck checks passed\n", g_checks);
	return 0;
}
