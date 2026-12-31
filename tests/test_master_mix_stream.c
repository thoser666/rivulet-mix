/*
 * Unit tests for the encoder (stream) mix guard helpers.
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
#include <string.h>

#include "master-mix-stream.h"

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

static void test_mask_sanitizing(void)
{
	CHECK(master_mix_stream_mask(0) == 0);
	CHECK(master_mix_stream_mask(0x3Fu) == 0x3Fu);
	/* Unknown high bits are dropped, valid bits are kept. */
	CHECK(master_mix_stream_mask(0xFFFFFFFFu) == 0x3Fu);
	CHECK(master_mix_stream_mask(0x80u | 0x04u) == 0x04u);
	CHECK(master_mix_stream_mask(0x40u) == 0u);
}

static void test_parse_obs_simple(void)
{
	struct master_mix_stream_routing r;
	memset(&r, 0x5A, sizeof(r));

	CHECK(master_mix_stream_parse_obs("Simple", NULL, NULL, "1", &r));
	CHECK(r.from_obs);
	CHECK(r.stream_mask == 0x01u);
	CHECK(r.record_mask == 0x01u);

	/* Simple recording on several tracks, case-insensitive mode. */
	CHECK(master_mix_stream_parse_obs("simple", "9", "99", "15", &r));
	CHECK(r.stream_mask == 0x01u);
	CHECK(r.record_mask == 0x0Fu);

	/* Older simple profiles have no RecTracks key and record track 1. */
	CHECK(master_mix_stream_parse_obs("Simple", NULL, NULL, NULL, &r));
	CHECK(r.from_obs);
	CHECK(r.record_mask == 0x01u);

	/* Empty recording selection is valid and distinct from missing. */
	CHECK(master_mix_stream_parse_obs("Simple", NULL, NULL, "0", &r));
	CHECK(r.from_obs);
	CHECK(r.record_mask == 0u);
}

static void test_parse_obs_advanced(void)
{
	struct master_mix_stream_routing r;

	CHECK(master_mix_stream_parse_obs("Advanced", "2", "5", "1", &r));
	CHECK(r.from_obs);
	CHECK(r.stream_mask == 0x02u);
	CHECK(r.record_mask == 0x05u);

	CHECK(master_mix_stream_parse_obs("Advanced", "6", "63", "1", &r));
	CHECK(r.stream_mask == 0x20u);
	CHECK(r.record_mask == 0x3Fu);

	/* Multiple streamed tracks are not part of OBS' advanced routing
	 * (TrackIndex names one track); out-of-range falls back. */
	CHECK(!master_mix_stream_parse_obs("Advanced", "7", "1", "1", &r));
	CHECK(!r.from_obs);
	CHECK(r.stream_mask == 0u && r.record_mask == 0u);
	CHECK(!master_mix_stream_parse_obs("Advanced", "0", "1", "1", &r));
	CHECK(!master_mix_stream_parse_obs("Advanced", NULL, "1", "1", &r));
	CHECK(!master_mix_stream_parse_obs("Advanced", "1", NULL, "1", &r));
	CHECK(!master_mix_stream_parse_obs("Advanced", "x", "1", "1", &r));

	/* Missing or unknown output mode cannot be read. */
	CHECK(!master_mix_stream_parse_obs(NULL, "1", "1", "1", &r));
	CHECK(!master_mix_stream_parse_obs("Whatever", "1", "1", "1", &r));
	CHECK(!r.from_obs);
	/* Non-numeric values and trailing garbage are rejected. */
	CHECK(!master_mix_stream_parse_obs("Simple", NULL, NULL, "1x", &r));
	CHECK(!master_mix_stream_parse_obs("Advanced", "1", "-1", "1", &r));
}

static void test_sum_selection(void)
{
	/* Two frames, two channels, six tracks with distinct values. */
	float t0[4] = {0.10f, 0.20f, 0.30f, 0.40f};
	float t1[4] = {0.05f, 0.05f, 0.05f, 0.05f};
	float t2[4] = {0.50f, 0.50f, 0.50f, 0.50f};
	float t3[4] = {1.00f, 0.00f, 0.00f, 0.00f};
	float *tracks[MASTER_MIX_STREAM_TRACKS] = {t0, t1, t2, t3, NULL, NULL};
	float out[4];
	float peak = -1.0f;

	/* Only track 1 (bit 0) and track 3 (bit 2). */
	master_mix_stream_sum_selected(out, tracks, MASTER_MIX_STREAM_TRACKS,
				       0x05u, 2, 2, &peak);
	CHECK_NEAR(out[0], 0.60, 1e-6);
	CHECK_NEAR(out[1], 0.70, 1e-6);
	CHECK_NEAR(out[2], 0.80, 1e-6);
	CHECK_NEAR(out[3], 0.90, 1e-6);
	CHECK_NEAR(peak, 0.90, 1e-6);

	/* Sum is not clamped: two loud tracks exceed 0 dBFS. */
	float loud0[4] = {0.80f, 0.80f, 0.80f, 0.80f};
	float loud1[4] = {0.70f, 0.70f, 0.70f, 0.70f};
	float *loud[MASTER_MIX_STREAM_TRACKS] = {loud0, loud1, NULL, NULL, NULL,
						  NULL};
	master_mix_stream_sum_selected(out, loud, MASTER_MIX_STREAM_TRACKS, 0x03u,
				       2, 2, &peak);
	CHECK_NEAR(out[0], 1.50, 1e-6);
	CHECK_NEAR(peak, 1.50, 1e-6);

	/* Unknown / missing tracks (NULL buffer or beyond track_count) are
	 * skipped without changing the sum. */
	master_mix_stream_sum_selected(out, tracks, 4, 0x3Fu, 2, 2, &peak);
	CHECK_NEAR(out[0], 1.65, 1e-6);
	CHECK_NEAR(out[1], 0.75, 1e-6);
	CHECK_NEAR(out[2], 0.85, 1e-6);
	CHECK_NEAR(out[3], 0.95, 1e-6);
	CHECK_NEAR(peak, 1.65, 1e-6);
	master_mix_stream_sum_selected(out, tracks, 1, 0x03u, 2, 2, &peak);
	CHECK_NEAR(out[0], 0.10, 1e-6);
	CHECK_NEAR(peak, 0.40, 1e-6);

	/* Earlier contents of out are overwritten. */
	memset(out, 0x7F, sizeof(out));
	master_mix_stream_sum_selected(out, tracks, 4, 0x01u, 2, 2, &peak);
	CHECK_NEAR(out[0], 0.10, 1e-6);
	CHECK_NEAR(out[3], 0.40, 1e-6);
}

static void test_empty_and_missing(void)
{
	float a[4] = {0.25f, 0.25f, 0.25f, 0.25f};
	float *tracks[MASTER_MIX_STREAM_TRACKS] = {a, NULL, NULL, NULL, NULL, NULL};
	float out[4];
	float peak = 1.0f;

	/* Empty selection measures silence. */
	memset(out, 0x7F, sizeof(out));
	master_mix_stream_sum_selected(out, tracks, MASTER_MIX_STREAM_TRACKS, 0,
				       2, 2, &peak);
	CHECK(out[0] == 0.0f && out[1] == 0.0f && out[2] == 0.0f &&
	      out[3] == 0.0f);
	CHECK(peak == 0.0f);

	/* Only selected tracks whose buffers are missing -> silence. */
	memset(out, 0x7F, sizeof(out));
	master_mix_stream_sum_selected(out, tracks, MASTER_MIX_STREAM_TRACKS, 0x3E,
				       2, 2, &peak);
	CHECK(out[0] == 0.0f && out[3] == 0.0f);
	CHECK(peak == 0.0f);

	/* Unknown high bits alone also mean silence. */
	master_mix_stream_sum_selected(out, tracks, MASTER_MIX_STREAM_TRACKS,
				       0xC0u, 2, 2, &peak);
	CHECK(out[0] == 0.0f);
	CHECK(peak == 0.0f);

	/* NULL arguments are safe. */
	master_mix_stream_sum_selected(NULL, tracks, MASTER_MIX_STREAM_TRACKS,
				       0x01u, 2, 2, &peak);
	CHECK(peak == 0.0f);
	master_mix_stream_sum_selected(out, NULL, MASTER_MIX_STREAM_TRACKS, 0x01u,
				       2, 2, &peak);
	CHECK(out[0] == 0.0f && peak == 0.0f);
	master_mix_stream_sum_selected(out, tracks, MASTER_MIX_STREAM_TRACKS, 0x01u,
				       2, 2, NULL);
	CHECK_NEAR(out[0], 0.25, 1e-6);
}

int main(void)
{
	test_mask_sanitizing();
	test_parse_obs_simple();
	test_parse_obs_advanced();
	test_sum_selection();
	test_empty_and_missing();

	if (g_failures) {
		fprintf(stderr, "%d of %d checks failed\n", g_failures, g_checks);
		return 1;
	}
	printf("stream mix: %d checks passed\n", g_checks);
	return 0;
}
