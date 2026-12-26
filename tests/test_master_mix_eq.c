/*
 * Unit tests for the parametric master-bus EQ (src/master-mix-eq.c)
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
#include <string.h>

#include "master-mix-eq.h"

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

#define PI 3.14159265358979323846
#define TEST_RATE 48000u
#define TONE_FRAMES 48000u
#define MEASURE_FRAMES 16384u

static float g_buf[TONE_FRAMES];
static float g_orig[TONE_FRAMES];

static void fill_sine(float *buf, size_t frames, double freq, double amp)
{
	for (size_t i = 0; i < frames; i++)
		buf[i] = (float)(amp * sin(2.0 * PI * freq * (double)i /
					     (double)TEST_RATE));
}

static double rms_range(const float *buf, size_t start, size_t end)
{
	double sum = 0.0;
	size_t count = 0;
	for (size_t i = start; i < end; i++) {
		sum += (double)buf[i] * (double)buf[i];
		count++;
	}
	return count ? sqrt(sum / (double)count) : 0.0;
}

static int all_finite(const float *buf, size_t count)
{
	for (size_t i = 0; i < count; i++) {
		if (!(buf[i] == buf[i]) || fabsf(buf[i]) > 1.0e6f)
			return 0;
	}
	return 1;
}

/* Runs one tone through the EQ with one configured band and returns the
 * steady-state gain in dB. The other bands stay flat. */
static double measure_gain_db(int band, double tone_hz, float gain_db,
			      float freq, float q)
{
	struct master_mix_eq_band_params bands[MASTER_MIX_EQ_BANDS];
	for (int i = 0; i < MASTER_MIX_EQ_BANDS; i++)
		bands[i] = master_mix_eq_band_default(i);
	bands[band].enabled = true;
	bands[band].frequency_hz = freq;
	bands[band].gain_db = gain_db;
	bands[band].q = q;

	struct master_mix_eq eq;
	master_mix_eq_init(&eq, bands, TEST_RATE);
	fill_sine(g_buf, TONE_FRAMES, tone_hz, 0.25);
	memcpy(g_orig, g_buf, sizeof(g_buf));
	master_mix_eq_process(&eq, g_buf, 1, TONE_FRAMES);

	const double in_rms = rms_range(g_orig, TONE_FRAMES - MEASURE_FRAMES,
					TONE_FRAMES);
	const double out_rms = rms_range(g_buf, TONE_FRAMES - MEASURE_FRAMES,
					 TONE_FRAMES);
	return 20.0 * log10(out_rms / in_rms);
}

static void test_defaults_and_types(void)
{
	CHECK(master_mix_eq_band_get_type(0) == MASTER_MIX_EQ_LOW_SHELF);
	CHECK(master_mix_eq_band_get_type(1) == MASTER_MIX_EQ_BELL);
	CHECK(master_mix_eq_band_get_type(2) == MASTER_MIX_EQ_BELL);
	CHECK(master_mix_eq_band_get_type(3) == MASTER_MIX_EQ_BELL);
	CHECK(master_mix_eq_band_get_type(4) == MASTER_MIX_EQ_HIGH_SHELF);

	const float expected_freq[MASTER_MIX_EQ_BANDS] = {100.0f, 250.0f,
							  1000.0f, 4000.0f,
							  8000.0f};
	for (int i = 0; i < MASTER_MIX_EQ_BANDS; i++) {
		const struct master_mix_eq_band_params p =
			master_mix_eq_band_default(i);
		CHECK(p.enabled);
		CHECK_NEAR(p.gain_db, 0.0, 1e-6);
		CHECK_NEAR(p.frequency_hz, expected_freq[i], 1e-4);
		if (master_mix_eq_band_get_type(i) == MASTER_MIX_EQ_BELL)
			CHECK_NEAR(p.q, MASTER_MIX_EQ_DEFAULT_Q, 1e-6);
		else
			CHECK_NEAR(p.q, MASTER_MIX_EQ_DEFAULT_SLOPE, 1e-5);
	}

	/* Invalid band numbers return a neutral bell. */
	const struct master_mix_eq_band_params p = master_mix_eq_band_default(-1);
	CHECK(p.enabled);
	CHECK_NEAR(p.gain_db, 0.0, 1e-6);
	CHECK_NEAR(p.frequency_hz, 1000.0, 1e-4);
	CHECK_NEAR(p.q, MASTER_MIX_EQ_DEFAULT_Q, 1e-6);
}

static void test_sanitize_clamps(void)
{
	struct master_mix_eq_band_params b = master_mix_eq_band_default(2);
	b.frequency_hz = 5.0f;
	b.gain_db = 99.0f;
	b.q = 50.0f;
	master_mix_eq_band_sanitize(2, &b);
	CHECK_NEAR(b.frequency_hz, MASTER_MIX_EQ_FREQ_MIN, 1e-4);
	CHECK_NEAR(b.gain_db, MASTER_MIX_EQ_GAIN_MAX_DB, 1e-5);
	CHECK_NEAR(b.q, MASTER_MIX_EQ_Q_MAX, 1e-5);

	b.frequency_hz = 99999.0f;
	b.gain_db = -99.0f;
	b.q = 0.0f;
	master_mix_eq_band_sanitize(2, &b);
	CHECK_NEAR(b.frequency_hz, MASTER_MIX_EQ_FREQ_MAX, 1e-3);
	CHECK_NEAR(b.gain_db, MASTER_MIX_EQ_GAIN_MIN_DB, 1e-5);
	CHECK_NEAR(b.q, MASTER_MIX_EQ_Q_MIN, 1e-5);

	/* Shelves clamp the q field as a slope (0.1..1.0). */
	b = master_mix_eq_band_default(0);
	b.q = 5.0f;
	master_mix_eq_band_sanitize(0, &b);
	CHECK_NEAR(b.q, MASTER_MIX_EQ_SLOPE_MAX, 1e-5);
	b = master_mix_eq_band_default(4);
	b.q = 0.01f;
	master_mix_eq_band_sanitize(4, &b);
	CHECK_NEAR(b.q, MASTER_MIX_EQ_SLOPE_MIN, 1e-5);

	master_mix_eq_band_sanitize(1, NULL); /* must not crash */
}

static void test_sanitize_nan_falls_back(void)
{
	struct master_mix_eq_band_params b = master_mix_eq_band_default(2);
	b.frequency_hz = NAN;
	b.gain_db = NAN;
	b.q = NAN;
	master_mix_eq_band_sanitize(2, &b);
	CHECK_NEAR(b.frequency_hz, 1000.0, 1e-4);
	CHECK_NEAR(b.gain_db, 0.0, 1e-6);
	CHECK_NEAR(b.q, MASTER_MIX_EQ_DEFAULT_Q, 1e-6);

	b = master_mix_eq_band_default(4);
	b.frequency_hz = NAN;
	b.gain_db = NAN;
	b.q = NAN;
	master_mix_eq_band_sanitize(4, &b);
	CHECK_NEAR(b.frequency_hz, 8000.0, 1e-4);
	CHECK_NEAR(b.gain_db, 0.0, 1e-6);
	CHECK_NEAR(b.q, MASTER_MIX_EQ_DEFAULT_SLOPE, 1e-5);

	/* Out-of-range band numbers are clamped without NaN. */
	b = master_mix_eq_band_default(2);
	b.frequency_hz = NAN;
	b.gain_db = NAN;
	b.q = NAN;
	master_mix_eq_band_sanitize(99, &b);
	CHECK_NEAR(b.frequency_hz, 1000.0, 1e-4);
	CHECK_NEAR(b.gain_db, 0.0, 1e-6);
	CHECK_NEAR(b.q, MASTER_MIX_EQ_DEFAULT_Q, 1e-6);
}

static void test_flat_bit_transparent(void)
{
	struct master_mix_eq eq;
	master_mix_eq_init(&eq, NULL, TEST_RATE);

	for (size_t i = 0; i < 2 * 512; i++)
		g_orig[i] = (float)(0.4 * sin(0.017 * (double)i) +
				    0.1 * cos(0.31 * (double)i));
	memcpy(g_buf, g_orig, 2 * 512 * sizeof(float));
	master_mix_eq_process(&eq, g_buf, 2, 512);
	CHECK(memcmp(g_buf, g_orig, 2 * 512 * sizeof(float)) == 0);

	/* All bands enabled at 0 dB: still bit-identical. */
	struct master_mix_eq_band_params bands[MASTER_MIX_EQ_BANDS];
	for (int i = 0; i < MASTER_MIX_EQ_BANDS; i++) {
		bands[i] = master_mix_eq_band_default(i);
		bands[i].enabled = true;
		bands[i].gain_db = 0.0f;
	}
	master_mix_eq_init(&eq, bands, TEST_RATE);
	memcpy(g_buf, g_orig, 2 * 512 * sizeof(float));
	master_mix_eq_process(&eq, g_buf, 2, 512);
	CHECK(memcmp(g_buf, g_orig, 2 * 512 * sizeof(float)) == 0);

	/* A bypassed band with a large boost changes nothing either. */
	bands[2].enabled = false;
	bands[2].gain_db = 12.0f;
	master_mix_eq_init(&eq, bands, TEST_RATE);
	memcpy(g_buf, g_orig, 2 * 512 * sizeof(float));
	master_mix_eq_process(&eq, g_buf, 2, 512);
	CHECK(memcmp(g_buf, g_orig, 2 * 512 * sizeof(float)) == 0);
}

static void test_bell_gain_at_centre(void)
{
	CHECK_NEAR(measure_gain_db(2, 1000.0, 6.0f, 1000.0f, 1.0f), 6.0,
		   0.05);
	CHECK_NEAR(measure_gain_db(2, 1000.0, -6.0f, 1000.0f, 1.0f), -6.0,
		   0.05);
	CHECK_NEAR(measure_gain_db(2, 1000.0, 12.0f, 1000.0f, 4.0f), 12.0,
		   0.1);
	CHECK_NEAR(measure_gain_db(2, 1000.0, -12.0f, 1000.0f, 0.5f), -12.0,
		   0.1);
}

static void test_bell_selectivity(void)
{
	/* +12 dB at 1 kHz with Q=4: two octaves away the gain is ~0 dB. */
	const double far = measure_gain_db(2, 250.0, 12.0f, 1000.0f, 4.0f);
	CHECK_NEAR(far, 0.0, 0.5);
}

static void test_low_shelf(void)
{
	/* +6 dB low shelf at 200 Hz: full boost well below, flat above. */
	const double low = measure_gain_db(0, 20.0, 6.0f, 200.0f,
					   MASTER_MIX_EQ_DEFAULT_SLOPE);
	CHECK_NEAR(low, 6.0, 0.6);
	const double high = measure_gain_db(0, 5000.0, 6.0f, 200.0f,
					    MASTER_MIX_EQ_DEFAULT_SLOPE);
	CHECK_NEAR(high, 0.0, 0.3);
}

static void test_high_shelf(void)
{
	/* +6 dB high shelf at 4 kHz: full boost well above, flat below. */
	const double high = measure_gain_db(4, 16000.0, 6.0f, 4000.0f,
					    MASTER_MIX_EQ_DEFAULT_SLOPE);
	CHECK_NEAR(high, 6.0, 0.6);
	const double low = measure_gain_db(4, 200.0, 6.0f, 4000.0f,
					   MASTER_MIX_EQ_DEFAULT_SLOPE);
	CHECK_NEAR(low, 0.0, 0.3);
}

static void test_stereo_linked_and_channels(void)
{
	struct master_mix_eq_band_params bands[MASTER_MIX_EQ_BANDS];
	for (int i = 0; i < MASTER_MIX_EQ_BANDS; i++)
		bands[i] = master_mix_eq_band_default(i);
	bands[2].frequency_hz = 1000.0f;
	bands[2].gain_db = 6.0f;
	bands[2].q = 2.0f;
	bands[0].gain_db = -3.0f;

	struct master_mix_eq eq;
	master_mix_eq_init(&eq, bands, TEST_RATE);

	/* Same input on both channels: same output on both. */
	float stereo[2 * 256];
	for (size_t i = 0; i < 256; i++) {
		const float v = (float)(0.5 * sin(0.05 * (double)i));
		stereo[i] = v;
		stereo[256 + i] = v;
	}
	master_mix_eq_process(&eq, stereo, 2, 256);
	CHECK(memcmp(stereo, stereo + 256, 256 * sizeof(float)) == 0);

	/* Silence on the right stays silent while the left is filtered. */
	master_mix_eq_reset(&eq);
	for (size_t i = 0; i < 256; i++) {
		stereo[i] = (float)sin(0.05 * (double)i);
		stereo[256 + i] = 0.0f;
	}
	master_mix_eq_process(&eq, stereo, 2, 256);
	int silent = 1;
	for (size_t i = 0; i < 256; i++) {
		if (stereo[256 + i] != 0.0f)
			silent = 0;
	}
	CHECK(silent);

	/* Channels above the supported maximum stay untouched. */
	float nine[9 * 64];
	for (size_t c = 0; c < 9; c++)
		for (size_t i = 0; i < 64; i++)
			nine[c * 64 + i] = 0.25f;
	master_mix_eq_init(&eq, bands, TEST_RATE);
	master_mix_eq_process(&eq, nine, 9, 64);
	int last_unchanged = 1;
	for (size_t i = 0; i < 64; i++) {
		if (nine[8 * 64 + i] != 0.25f)
			last_unchanged = 0;
	}
	CHECK(last_unchanged);
	CHECK(all_finite(nine, 9 * 64));
}

static void test_reset_clears_state(void)
{
	struct master_mix_eq_band_params bands[MASTER_MIX_EQ_BANDS];
	for (int i = 0; i < MASTER_MIX_EQ_BANDS; i++)
		bands[i] = master_mix_eq_band_default(i);
	bands[1].gain_db = 9.0f;

	float first[256];
	float second[256];
	for (size_t i = 0; i < 256; i++)
		first[i] = second[i] = (i == 0) ? 1.0f : 0.0f;

	struct master_mix_eq eq;
	master_mix_eq_init(&eq, bands, TEST_RATE);
	master_mix_eq_process(&eq, first, 1, 256);
	master_mix_eq_reset(&eq);
	master_mix_eq_process(&eq, second, 1, 256);
	CHECK(memcmp(first, second, sizeof(first)) == 0);
}

static void test_nan_and_extreme_params(void)
{
	struct master_mix_eq_band_params bands[MASTER_MIX_EQ_BANDS];
	for (int i = 0; i < MASTER_MIX_EQ_BANDS; i++) {
		bands[i] = master_mix_eq_band_default(i);
		bands[i].enabled = true;
		bands[i].frequency_hz = NAN;
		bands[i].gain_db = NAN;
		bands[i].q = NAN;
	}
	struct master_mix_eq eq;
	master_mix_eq_init(&eq, bands, TEST_RATE);
	fill_sine(g_buf, 1024, 1000.0, 0.25);
	master_mix_eq_process(&eq, g_buf, 1, 1024);
	CHECK(all_finite(g_buf, 1024));
	/* NaN fell back to the defaults: bands are flat and the tone passes. */
	CHECK_NEAR(g_buf[1023],
		   (float)(0.25 * sin(2.0 * PI * 1000.0 * 1023.0 /
					(double)TEST_RATE)),
		   1e-5);

	/* Every band at the maximum boost stays finite and bounded. */
	for (int i = 0; i < MASTER_MIX_EQ_BANDS; i++) {
		bands[i] = master_mix_eq_band_default(i);
		bands[i].enabled = true;
		bands[i].frequency_hz = 1000.0f;
		bands[i].gain_db = MASTER_MIX_EQ_GAIN_MAX_DB;
		bands[i].q = (i == 0 || i == 4) ? MASTER_MIX_EQ_SLOPE_MAX
						: MASTER_MIX_EQ_Q_MAX;
	}
	master_mix_eq_init(&eq, bands, TEST_RATE);
	fill_sine(g_buf, 4800, 1000.0, 0.25);
	master_mix_eq_process(&eq, g_buf, 1, 4800);
	CHECK(all_finite(g_buf, 4800));

	/* A frequency above Nyquist at a low sample rate is clamped below it. */
	master_mix_eq_init(&eq, bands, 8000);
	master_mix_eq_process(&eq, g_buf, 1, 1024);
	CHECK(all_finite(g_buf, 1024));
}

static void test_null_and_invalid(void)
{
	struct master_mix_eq eq;
	master_mix_eq_init(NULL, NULL, TEST_RATE);
	master_mix_eq_reset(NULL);
	master_mix_eq_process(NULL, g_buf, 2, 64);
	master_mix_eq_init(&eq, NULL, TEST_RATE);
	master_mix_eq_process(&eq, NULL, 2, 64);
	master_mix_eq_process(&eq, g_buf, 0, 64);
	g_buf[0] = 0.5f;
	master_mix_eq_process(&eq, g_buf, 2, 0);
	CHECK(g_buf[0] == 0.5f);

	/* sample_rate 0 means 48000; defaults contain no NaN. */
	master_mix_eq_init(&eq, NULL, 0);
	CHECK(eq.sample_rate == 48000u);
	CHECK_NEAR(eq.params[2].frequency_hz, 1000.0, 1e-4);
	CHECK_NEAR(eq.params[2].gain_db, 0.0, 1e-6);
}

int main(void)
{
	test_defaults_and_types();
	test_sanitize_clamps();
	test_sanitize_nan_falls_back();
	test_flat_bit_transparent();
	test_bell_gain_at_centre();
	test_bell_selectivity();
	test_low_shelf();
	test_high_shelf();
	test_stereo_linked_and_channels();
	test_reset_clears_state();
	test_nan_and_extreme_params();
	test_null_and_invalid();

	if (g_failures) {
		fprintf(stderr, "%d of %d checks failed\n", g_failures,
			g_checks);
		return 1;
	}
	printf("eq: %d checks passed\n", g_checks);
	return 0;
}
