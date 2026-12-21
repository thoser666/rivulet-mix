/*
 * Unit tests for the master bus compressor (src/master-mix-compress.c)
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

#include "master-mix-compress.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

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

static void fill_sine(float *buf, size_t frames, double freq, double amp,
		      unsigned rate)
{
	for (size_t f = 0; f < frames; f++)
		buf[f] = (float)(amp * sin(2.0 * M_PI * freq * (double)f /
					   (double)rate));
}

static float peak_of(const float *buf, size_t frames)
{
	float peak = 0.0f;
	for (size_t f = 0; f < frames; f++) {
		const float a = fabsf(buf[f]);
		if (a > peak)
			peak = a;
	}
	return peak;
}

static void test_below_threshold_passes_through(void)
{
	const size_t frames = 4096;
	float *buf = calloc(frames, sizeof(float));
	float *copy = calloc(frames, sizeof(float));
	fill_sine(buf, frames, 1000.0, 0.1, 48000);
	memcpy(copy, buf, frames * sizeof(float));

	struct master_mix_compressor c;
	master_mix_compressor_init(&c, -12.0f, 4.0f, 10.0f, 200.0f, 48000);
	/* 0.1 peak is about -20 dBFS, well below -12 dB. */
	const float reduction = master_mix_compressor_process(&c, buf, 1,
							     frames);
	CHECK_NEAR(reduction, 0.0f, 1e-6);
	for (size_t f = 0; f < frames; f++)
		CHECK(buf[f] == copy[f]);

	free(buf);
	free(copy);
}

static void fill_square(float *buf, size_t frames, double amp)
{
	for (size_t f = 0; f < frames; f++)
		buf[f] = (f % 2) ? (float)amp : -(float)amp;
}

static void test_ratio_reduces_above_threshold(void)
{
	const size_t frames = 48000;
	/* A square wave at +-1.0 keeps the peak detector at 0 dBFS, so the
	 * steady-state reduction is exactly 12 * (1 - 1/ratio) dB. */
	float *buf = calloc(frames, sizeof(float));
	fill_square(buf, frames, 1.0);
	struct master_mix_compressor c;
	master_mix_compressor_init(&c, -12.0f, 4.0f, 5.0f, 200.0f, 48000);
	float reduction = 0.0f;
	for (size_t start = 0; start < frames; start += 4096) {
		const size_t n = frames - start < 4096 ? frames - start : 4096;
		const float r = master_mix_compressor_process(
			&c, buf + start, 1, n);
		if (r > reduction)
			reduction = r;
	}
	/* The last half second is fully settled: reduction is 9 dB. */
	CHECK_NEAR(reduction, 9.0f, 0.3);
	const float tail_peak = peak_of(buf + frames - 4096, 4096);
	CHECK_NEAR(tail_peak, powf(10.0f, -9.0f / 20.0f), 0.01f);

	/* A sine has a lower smoothed detector level (about -2 dB below its
	 * sample peak), so it reduces by a bit less than the square wave. */
	float *sine = calloc(frames, sizeof(float));
	fill_sine(sine, frames, 1000.0, 1.0, 48000);
	master_mix_compressor_init(&c, -12.0f, 4.0f, 5.0f, 200.0f, 48000);
	float sine_reduction = 0.0f;
	for (size_t start = 0; start < frames; start += 4096) {
		const size_t n = frames - start < 4096 ? frames - start : 4096;
		const float r = master_mix_compressor_process(
			&c, sine + start, 1, n);
		if (r > sine_reduction)
			sine_reduction = r;
	}
	CHECK(sine_reduction > 7.5f && sine_reduction < 9.0f);

	/* 2:1 gives less reduction: 12 * (1 - 1/2) = 6 dB. */
	float *buf2 = calloc(frames, sizeof(float));
	fill_square(buf2, frames, 1.0);
	master_mix_compressor_init(&c, -12.0f, 2.0f, 5.0f, 200.0f, 48000);
	float reduction2 = 0.0f;
	for (size_t start = 0; start < frames; start += 4096) {
		const size_t n = frames - start < 4096 ? frames - start : 4096;
		const float r = master_mix_compressor_process(
			&c, buf2 + start, 1, n);
		if (r > reduction2)
			reduction2 = r;
	}
	CHECK(reduction2 < reduction);
	CHECK_NEAR(reduction2, 6.0f, 0.3);

	/* Ratio 1:1 never compresses. */
	float *buf3 = calloc(frames, sizeof(float));
	fill_square(buf3, frames, 1.0);
	master_mix_compressor_init(&c, -12.0f, 1.0f, 5.0f, 200.0f, 48000);
	const float flat = master_mix_compressor_process(&c, buf3, 1, frames);
	CHECK_NEAR(flat, 0.0f, 1e-6);

	free(buf);
	free(sine);
	free(buf2);
	free(buf3);
}

static void test_stereo_linked_gain(void)
{
	const size_t frames = 8192;
	/* Planar stereo: left is hot, right is a quarter of it. The shared
	 * detector must apply the same gain to both channels. */
	float *stereo = calloc(frames * 2, sizeof(float));
	float *original = calloc(frames * 2, sizeof(float));
	for (size_t f = 0; f < frames; f++) {
		stereo[f] = (float)sin(2.0 * M_PI * 1000.0 * (double)f /
				       48000.0);
		stereo[frames + f] = 0.25f * stereo[f];
	}
	memcpy(original, stereo, frames * 2 * sizeof(float));

	struct master_mix_compressor c;
	master_mix_compressor_init(&c, -12.0f, 4.0f, 1.0f, 100.0f, 48000);
	const float r = master_mix_compressor_process(&c, stereo, 2, frames);
	CHECK(r > 0.0f);

	/* At every instant both channels get the same gain: the envelope
	 * moves during the block, so compare left and right per frame. */
	int compared = 0;
	for (size_t f = 0; f < frames; f++) {
		if (fabsf(original[f]) <= 0.5f)
			continue;
		const float gl = stereo[f] / original[f];
		const float gr = stereo[frames + f] / original[frames + f];
		CHECK_NEAR(gl, gr, 1e-4);
		CHECK(gl > 0.0f && gl <= 1.0f);
		compared++;
	}
	CHECK(compared > 100);
	CHECK(r > 0.0f);

	free(stereo);
	free(original);
}

static void test_release_recovers(void)
{
	const size_t frames = 4800;
	float *hot = calloc(frames, sizeof(float));
	float *quiet = calloc(frames, sizeof(float));
	fill_sine(hot, frames, 1000.0, 1.0, 48000);
	fill_sine(quiet, frames, 1000.0, 0.01, 48000);

	struct master_mix_compressor c;
	master_mix_compressor_init(&c, -12.0f, 4.0f, 1.0f, 50.0f, 48000);
	master_mix_compressor_process(&c, hot, 1, frames);
	CHECK(c.envelope_db > -20.0f);
	master_mix_compressor_process(&c, quiet, 1, frames);
	/* 50 ms release at 48 kHz: after 100 ms (4800 frames) the envelope
	 * has almost fully returned to the quiet level. */
	CHECK(c.envelope_db < -35.0f);
	/* The end of the quiet block is past the release: the samples are
	 * unchanged. */
	CHECK_NEAR(quiet[frames - 1], 0.01f * sin(2.0 * M_PI * 1000.0 *
						 (double)(frames - 1) / 48000.0),
		   1e-5);

	/* Long release recovers more slowly than a short one. */
	struct master_mix_compressor slow;
	master_mix_compressor_init(&slow, -12.0f, 4.0f, 1.0f, 1000.0f,
				   48000);
	master_mix_compressor_process(&slow, hot, 1, frames);
	master_mix_compressor_process(&slow, quiet, 1, frames);
	CHECK(slow.envelope_db > c.envelope_db);

	free(hot);
	free(quiet);
}

static void test_reset_clears_envelope(void)
{
	struct master_mix_compressor c;
	master_mix_compressor_init(&c, -12.0f, 4.0f, 10.0f, 200.0f, 48000);
	c.envelope_db = -3.0f;
	master_mix_compressor_reset(&c);
	CHECK_NEAR(c.envelope_db, -120.0f, 1e-6);
}

static void test_parameter_sanitizing(void)
{
	struct master_mix_compressor c;
	master_mix_compressor_init(&c, NAN, NAN, NAN, NAN, 0);
	CHECK_NEAR(c.threshold_db, MASTER_MIX_COMPRESS_DEFAULT_THRESHOLD_DB,
		   1e-6);
	CHECK_NEAR(c.ratio, MASTER_MIX_COMPRESS_DEFAULT_RATIO, 1e-6);
	CHECK_NEAR(c.attack_ms, MASTER_MIX_COMPRESS_DEFAULT_ATTACK_MS, 1e-6);
	CHECK_NEAR(c.release_ms, MASTER_MIX_COMPRESS_DEFAULT_RELEASE_MS,
		   1e-6);
	CHECK(c.sample_rate == 48000);
	CHECK(c.attack > 0.0f && c.attack <= 1.0f);
	CHECK(c.release > 0.0f && c.release <= 1.0f);

	master_mix_compressor_init(&c, -999.0f, 0.0f, -5.0f, -5.0f, 44100);
	CHECK_NEAR(c.threshold_db, -60.0f, 1e-6);
	CHECK_NEAR(c.ratio, MASTER_MIX_COMPRESS_DEFAULT_RATIO, 1e-6);
	CHECK(c.attack_ms >= 0.1f);
	CHECK(c.release_ms >= 1.0f);

	master_mix_compressor_init(&c, 50.0f, 100.0f, 1000.0f, 100000.0f,
				   44100);
	CHECK_NEAR(c.threshold_db, 0.0f, 1e-6);
	CHECK_NEAR(c.ratio, 20.0f, 1e-6);
	CHECK(c.attack_ms <= 200.0f);
	CHECK(c.release_ms <= 2000.0f);

	/* Hand-edited struct: process must not silence or divide by zero. */
	struct master_mix_compressor broken;
	memset(&broken, 0, sizeof(broken));
	broken.ratio = 0.0f;
	broken.envelope_db = NAN;
	float sample[4] = {0.5f, -0.5f, 0.25f, -0.25f};
	const float r = master_mix_compressor_process(&broken, sample, 1, 4);
	CHECK(r >= 0.0f && isfinite(r));
	for (int i = 0; i < 4; i++)
		CHECK(isfinite(sample[i]));
}

static void test_degenerate_inputs(void)
{
	struct master_mix_compressor c;
	master_mix_compressor_init(&c, -12.0f, 4.0f, 10.0f, 200.0f, 48000);
	CHECK(master_mix_compressor_process(NULL, NULL, 0, 0) == 0.0f);
	CHECK(master_mix_compressor_process(&c, NULL, 1, 4) == 0.0f);
	float sample = 0.5f;
	CHECK(master_mix_compressor_process(&c, &sample, 0, 1) == 0.0f);
	CHECK(master_mix_compressor_process(&c, &sample, 1, 0) == 0.0f);
	master_mix_compressor_init(NULL, -12.0f, 4.0f, 10.0f, 200.0f, 48000);
	master_mix_compressor_reset(NULL);

	/* Odd frame count and silence. */
	float silence[7] = {0};
	CHECK_NEAR(master_mix_compressor_process(&c, silence, 1, 7), 0.0f,
		   1e-6);
	float odd[7] = {0.5f, -0.5f, 0.5f, -0.5f, 0.5f, -0.5f, 0.5f};
	CHECK(master_mix_compressor_process(&c, odd, 1, 7) >= 0.0f);
}

int main(void)
{
	test_below_threshold_passes_through();
	test_ratio_reduces_above_threshold();
	test_stereo_linked_gain();
	test_release_recovers();
	test_reset_clears_envelope();
	test_parameter_sanitizing();
	test_degenerate_inputs();

	if (g_failures) {
		fprintf(stderr, "%d of %d checks failed\n", g_failures,
			g_checks);
		return 1;
	}
	printf("compress: %d checks passed\n", g_checks);
	return 0;
}
