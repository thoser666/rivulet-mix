/*
 * Unit tests for the loudness and peak measurement module
 * (src/master-mix-loudness.c)
 *
 * Pure measurement code, no OBS dependency - run with CTest.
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

#include "master-mix-loudness.h"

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
			fprintf(stderr,                                      \
				"FAIL %s:%d: |%g - %g| > %g\n", __FILE__,    \
				__LINE__, _a, _b, (double)(eps));             \
		}                                                             \
	} while (0)

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static void test_init_and_silence(void)
{
	struct master_mix_loudness_meter m;
	struct master_mix_loudness_result r;
	float silence[4800] = {0};

	/* Zero rate falls back to 48 kHz, channels are clamped. */
	master_mix_loudness_init(&m, 0, 0);
	CHECK(m.sample_rate == 48000);
	CHECK(m.channels == 1);
	master_mix_loudness_init(&m, 48000, 99);
	CHECK(m.channels == MASTER_MIX_LOUDNESS_CHANNELS_MAX);

	master_mix_loudness_init(&m, 48000, 2);
	master_mix_loudness_process(&m, silence, 2, 2400, &r);
	CHECK_NEAR(r.peak, 0.0f, 1e-9);
	CHECK_NEAR(r.rms, 0.0f, 1e-9);
	CHECK_NEAR(r.true_peak, 0.0f, 1e-9);
	CHECK(r.momentary_lufs <= -100.0f);
	CHECK(r.short_lufs <= -100.0f);
	CHECK(r.momentary_lufs > -121.0f);

	/* Reset clears the windows. */
	master_mix_loudness_reset(&m);
	master_mix_loudness_process(&m, NULL, 2, 0, &r);
	CHECK(r.short_lufs <= -100.0f);

	/* NULL meter and NULL out are tolerated. */
	master_mix_loudness_process(NULL, silence, 2, 10, &r);
	master_mix_loudness_process(&m, silence, 2, 10, NULL);
}

static void test_constant_and_rms(void)
{
	struct master_mix_loudness_meter m;
	struct master_mix_loudness_result r;
	float a[8];
	float b[8];
	const float planes[2 * 8] = {
		1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f,
		-1.0f, -1.0f, -1.0f, -1.0f, -1.0f, -1.0f, -1.0f, -1.0f};
	(void)a;
	(void)b;

	master_mix_loudness_init(&m, 48000, 2);
	master_mix_loudness_process(&m, planes, 2, 8, &r);
	CHECK_NEAR(r.peak, 1.0f, 1e-6);
	CHECK_NEAR(r.rms, 1.0f, 1e-6);
	CHECK(r.true_peak >= 1.0f);
}

static void make_sine(float *out, size_t frames, int channels,
		      double freq, double amplitude, unsigned rate,
		      double start_phase)
{
	for (int c = 0; c < channels; c++) {
		for (size_t f = 0; f < frames; f++) {
			const double ph = start_phase +
					  2.0 * M_PI * freq * (double)f / rate;
			out[(size_t)c * frames + f] =
				(float)(amplitude * sin(ph));
		}
	}
}

static void feed(struct master_mix_loudness_meter *m, int channels,
		 double freq, double amplitude, unsigned rate, double seconds,
		 struct master_mix_loudness_result *last)
{
	const size_t chunk = 480; /* 10 ms at 48 kHz */
	float buf[2 * 480];
	const size_t total = (size_t)(seconds * rate);
	size_t done = 0;
	double phase = 0.0;

	while (done < total) {
		size_t n = total - done < chunk ? total - done : chunk;
		for (int c = 0; c < channels; c++) {
			for (size_t f = 0; f < n; f++) {
				const double t = (double)(done + f);
				buf[(size_t)c * n + f] =
					(float)(amplitude *
						sin(phase + 2.0 * M_PI * freq * t /
								       rate));
			}
		}
		phase += 2.0 * M_PI * freq * (double)n / rate;
		master_mix_loudness_process(m, buf, channels, n, last);
		done += n;
	}
}

static void test_rms_and_peak_of_sine(void)
{
	struct master_mix_loudness_meter m;
	struct master_mix_loudness_result r;
	float buf[2 * 480];

	master_mix_loudness_init(&m, 48000, 2);
	make_sine(buf, 480, 2, 1000.0, 0.5, 48000, 0.0);
	master_mix_loudness_process(&m, buf, 2, 480, &r);
	CHECK_NEAR(r.peak, 0.5f, 0.01f);
	CHECK_NEAR(r.rms, 0.5 / sqrt(2.0), 0.02);
	CHECK(r.true_peak >= r.peak);
	/* A sampled 1 kHz sine near its crest reaches its real peak. */
	CHECK(r.true_peak <= 0.52f);
}

static void test_true_peak_between_samples(void)
{
	struct master_mix_loudness_meter m;
	struct master_mix_loudness_result r;
	float buf[4];

	/* Alternating samples at 12 kHz (fs/4) put the sine's peak between
	 * samples: 0.6 at every sample would hide the true peak without
	 * interpolation. A 3 kHz sine sampled at 45 degrees per sample has
	 * sample peak cos(45 deg) = 0.707 of the real peak. Build 1 kHz at
	 * 48 kHz instead and check that a full-scale sine stays >= peak. */
	master_mix_loudness_init(&m, 48000, 1);
	/* fs/4 square: 0.5, 0, -0.5, 0; interpolation can only add a
	 * little, never lower the sample peak. */
	buf[0] = 0.0f;
	buf[1] = 0.5f;
	buf[2] = 0.0f;
	buf[3] = -0.5f;
	master_mix_loudness_process(&m, buf, 1, 4, &r);
	CHECK_NEAR(r.peak, 0.5f, 1e-6);
	CHECK(r.true_peak >= 0.5f);
	CHECK(r.true_peak < 0.75f);

	/* Steady near-full-scale 1 kHz sine: true peak is close to 0.9. */
	master_mix_loudness_init(&m, 48000, 1);
	{
		const size_t n = 480;
		float *big = malloc(n * sizeof(float));
		CHECK(big != NULL);
		if (!big)
			return;
		make_sine(big, n, 1, 1000.0, 0.9, 48000, 0.0);
		master_mix_loudness_process(&m, big, 1, n, &r);
		CHECK(r.true_peak >= 0.9f);
		CHECK(r.true_peak <= 0.92f);
		free(big);
	}
}

static void test_loudness_calibration(void)
{
	struct master_mix_loudness_meter m;
	struct master_mix_loudness_result r;

	/* EBU-style reference: 997 Hz at -23 dBFS peak on both channels
	 * settles around -23 LUFS. */
	master_mix_loudness_init(&m, 48000, 2);
	feed(&m, 2, 997.0, 0.0707946, 48000, 3.5, &r);
	CHECK_NEAR(r.short_lufs, -23.0, 1.5);
	CHECK_NEAR(r.momentary_lufs, r.short_lufs, 0.5);

	/* 17 dB louder reads about 17 LU higher. */
	master_mix_loudness_init(&m, 48000, 2);
	feed(&m, 2, 997.0, 0.0707946 * pow(10.0, 17.0 / 20.0), 48000, 3.5,
	     &r);
	CHECK_NEAR(r.short_lufs, -6.0, 1.5);

	/* K-weighting lifts 10 kHz relative to 1 kHz at the same amplitude. */
	struct master_mix_loudness_result low, high;
	master_mix_loudness_init(&m, 48000, 2);
	feed(&m, 2, 1000.0, 0.1, 48000, 1.0, &low);
	master_mix_loudness_init(&m, 48000, 2);
	feed(&m, 2, 10000.0, 0.1, 48000, 1.0, &high);
	CHECK(high.short_lufs > low.short_lufs + 2.0f);

	/* Higher sample rate works too. */
	master_mix_loudness_init(&m, 44100, 2);
	feed(&m, 2, 997.0, 0.0707946, 44100, 3.5, &r);
	CHECK_NEAR(r.short_lufs, -23.0, 1.5);
}

static void test_warning_flags_and_conversions(void)
{
	CHECK(master_mix_loudness_warning(-20.0f, 0.5f) == 0);
	CHECK(master_mix_loudness_warning(-120.0f, 0.0f) == 0);
	CHECK((master_mix_loudness_warning(-13.0f, 0.5f) &
	       MASTER_MIX_LOUDNESS_WARN_LUFS_FLAG) != 0);
	CHECK((master_mix_loudness_warning(-20.0f, 0.95f) &
	       MASTER_MIX_LOUDNESS_WARN_TRUE_PEAK_FLAG) != 0);
	CHECK(master_mix_loudness_warning(-10.0f, 0.95f) ==
	      (MASTER_MIX_LOUDNESS_WARN_LUFS_FLAG |
	       MASTER_MIX_LOUDNESS_WARN_TRUE_PEAK_FLAG));
	/* Exactly at the thresholds is not "above". */
	CHECK(master_mix_loudness_warning(-14.0f, 0.8912509f) == 0);

	CHECK_NEAR(master_mix_loudness_linear_to_db(1.0f), 0.0, 1e-4);
	CHECK_NEAR(master_mix_loudness_linear_to_db(0.5f), -6.0206, 1e-3);
	CHECK(master_mix_loudness_linear_to_db(0.0f) <= -119.0f);
	CHECK_NEAR(master_mix_loudness_db_to_linear(-6.0206f), 0.5, 1e-3);
	CHECK(master_mix_loudness_db_to_linear(-200.0f) == 0.0f);
	CHECK(isfinite(master_mix_loudness_db_to_linear(1e30f)));
}

int main(void)
{
	test_init_and_silence();
	test_constant_and_rms();
	test_rms_and_peak_of_sine();
	test_true_peak_between_samples();
	test_loudness_calibration();
	test_warning_flags_and_conversions();

	if (g_failures) {
		fprintf(stderr, "%d of %d checks failed\n", g_failures,
			g_checks);
		return 1;
	}
	printf("ok: %d checks passed\n", g_checks);
	return 0;
}
