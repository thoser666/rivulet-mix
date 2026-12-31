/*
 * Unit tests for the per-track faders and mute (src/master-mix-track.c)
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

#include "master-mix-track.h"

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

static void test_gain_clamp(void)
{
	CHECK_NEAR(master_mix_track_gain_clamp(0.5f), 0.5f, 1e-6);
	CHECK_NEAR(master_mix_track_gain_clamp(1.0f), 1.0f, 1e-6);
	CHECK_NEAR(master_mix_track_gain_clamp(1.5f), 1.5f, 1e-6);
	CHECK_NEAR(master_mix_track_gain_clamp(2.0f), 1.5f, 1e-6);
	CHECK_NEAR(master_mix_track_gain_clamp(0.0f), 0.0f, 1e-6);
	CHECK_NEAR(master_mix_track_gain_clamp(-0.5f), 0.0f, 1e-6);
	CHECK_NEAR(master_mix_track_gain_clamp(NAN), 0.0f, 1e-6);
	CHECK_NEAR(master_mix_track_gain_clamp(INFINITY), 1.5f, 1e-6);
}

static void test_apply_gain_and_peak(void)
{
	/* Two tracks, one channel, three frames. */
	float t0[3] = {0.8f, -0.4f, 0.2f};
	float t1[3] = {0.5f, -1.0f, 0.25f};
	float *tracks[2] = {t0, t1};
	const float gains[2] = {0.5f, 1.5f};
	const unsigned char muted[2] = {0, 0};
	float peaks[2] = {-1.0f, -1.0f};

	master_mix_track_apply(tracks, 2, gains, muted, 1, 3, peaks);

	CHECK_NEAR(t0[0], 0.4f, 1e-6);
	CHECK_NEAR(t0[1], -0.2f, 1e-6);
	CHECK_NEAR(t0[2], 0.1f, 1e-6);
	CHECK_NEAR(peaks[0], 0.4f, 1e-6);
	CHECK_NEAR(t1[0], 0.75f, 1e-6);
	CHECK_NEAR(t1[1], -1.5f, 1e-6);
	CHECK_NEAR(t1[2], 0.375f, 1e-6);
	CHECK_NEAR(peaks[1], 1.5f, 1e-6);
}

static void test_mute_zeroes_buffer_and_peak(void)
{
	float t0[4] = {0.9f, -0.2f, 0.3f, -0.7f};
	float *tracks[1] = {t0};
	const float gains[1] = {1.0f};
	const unsigned char muted[1] = {1};
	float peaks[1] = {99.0f};

	master_mix_track_apply(tracks, 1, gains, muted, 1, 4, peaks);

	CHECK(t0[0] == 0.0f && t0[1] == 0.0f && t0[2] == 0.0f &&
	      t0[3] == 0.0f);
	CHECK(peaks[0] == 0.0f);
}

static void test_stereo_planar_layout(void)
{
	/* Planet buffer: channel 0 frames then channel 1 frames. */
	float t0[6] = {0.1f, -0.5f, 0.25f, 0.8f, -0.2f, 0.4f};
	float *tracks[1] = {t0};
	const float gains[1] = {2.0f};
	float peaks[1] = {0.0f};

	master_mix_track_apply(tracks, 1, gains, NULL, 2, 3, peaks);

	/* Clamped to 1.5. */
	CHECK_NEAR(t0[0], 0.15f, 1e-6);
	CHECK_NEAR(t0[1], -0.75f, 1e-6);
	CHECK_NEAR(t0[2], 0.375f, 1e-6);
	CHECK_NEAR(t0[3], 1.2f, 1e-6);
	CHECK_NEAR(t0[4], -0.3f, 1e-6);
	CHECK_NEAR(t0[5], 0.6f, 1e-6);
	CHECK_NEAR(peaks[0], 1.2f, 1e-6);
}

static void test_null_gains_and_muted_fallbacks(void)
{
	float t0[2] = {0.3f, -0.6f};
	float *tracks[1] = {t0};
	float peaks[1] = {-1.0f};

	master_mix_track_apply(tracks, 1, NULL, NULL, 1, 2, peaks);
	CHECK_NEAR(t0[0], 0.3f, 1e-6);
	CHECK_NEAR(t0[1], -0.6f, 1e-6);
	CHECK_NEAR(peaks[0], 0.6f, 1e-6);
}

static void test_null_and_empty_safety(void)
{
	float t0[2] = {0.5f, -0.5f};
	float *tracks[2] = {NULL, t0};
	const float gains[2] = {1.0f, 0.5f};
	float peaks[2] = {5.0f, 5.0f};

	master_mix_track_apply(NULL, 2, gains, NULL, 1, 2, peaks);
	CHECK(peaks[0] == 0.0f && peaks[1] == 0.0f);

	peaks[0] = 5.0f;
	peaks[1] = 5.0f;
	master_mix_track_apply(tracks, 2, gains, NULL, 1, 2, peaks);
	CHECK(peaks[0] == 0.0f);
	CHECK_NEAR(t0[0], 0.25f, 1e-6);
	CHECK_NEAR(peaks[1], 0.25f, 1e-6);

	/* No reporting buffer, no crash. */
	master_mix_track_apply(tracks, 2, gains, NULL, 1, 2, NULL);

	/* Zero frames or channels: buffer unchanged, peak zero. */
	float t1[2] = {0.7f, -0.7f};
	float *one[1] = {t1};
	float peak = 5.0f;
	master_mix_track_apply(one, 1, gains, NULL, 1, 0, &peak);
	CHECK(peak == 0.0f);
	CHECK_NEAR(t1[0], 0.7f, 1e-6);
	peak = 5.0f;
	master_mix_track_apply(one, 1, gains, NULL, 0, 2, &peak);
	CHECK(peak == 0.0f);
	CHECK_NEAR(t1[1], -0.7f, 1e-6);

	/* Zero tracks is a no-op. */
	master_mix_track_apply(tracks, 0, gains, NULL, 1, 2, NULL);
}

static void test_zero_gain_and_nan_gain(void)
{
	float t0[2] = {0.8f, -0.8f};
	float *tracks[1] = {t0};
	const float gains[1] = {0.0f};
	float peaks[1] = {1.0f};

	master_mix_track_apply(tracks, 1, gains, NULL, 1, 2, peaks);
	CHECK(t0[0] == 0.0f && t0[1] == 0.0f);
	CHECK(peaks[0] == 0.0f);

	t0[0] = 0.8f;
	t0[1] = -0.8f;
	const float nan_gain[1] = {NAN};
	master_mix_track_apply(tracks, 1, nan_gain, NULL, 1, 2, peaks);
	CHECK(t0[0] == 0.0f && t0[1] == 0.0f);
	CHECK(peaks[0] == 0.0f);
}

static void test_ramp_mute_and_unmute(void)
{
	/* One track, 480 frames (10 ms at 48 kHz), ramp starts at the gain. */
	float track[480];
	for (int i = 0; i < 480; i++)
		track[i] = 1.0f;
	float *tracks[1] = {track};
	const float gains[1] = {0.8f};
	const unsigned char on[1] = {0};
	const unsigned char muted[1] = {1};
	float peaks[1] = {0.0f};
	struct master_mix_ramp ramps[1];
	master_mix_ramp_init(&ramps[0], 48000, 0.8f);

	/* Steady state: no fade. */
	master_mix_track_apply_ramp(tracks, 1, gains, on, ramps, 1, 480,
				    peaks);
	CHECK_NEAR(peaks[0], 0.8f, 1e-6);

	/* Mute: after 240 frames it is half way, not silent yet. */
	for (int i = 0; i < 480; i++)
		track[i] = 1.0f;
	master_mix_track_apply_ramp(tracks, 1, gains, muted, ramps, 1, 240,
				    peaks);
	CHECK(peaks[0] > 0.0f);
	CHECK(peaks[0] < 0.8f);
	CHECK_NEAR(track[239], 0.4f, 1e-4);

	/* The rest of the ramp reaches exact silence. */
	master_mix_track_apply_ramp(tracks, 1, gains, muted, ramps, 1, 240,
				    peaks);
	CHECK(ramps[0].current == 0.0f);
	CHECK(track[239] == 0.0f);
	for (int i = 0; i < 480; i++)
		track[i] = 1.0f;
	master_mix_track_apply_ramp(tracks, 1, gains, muted, ramps, 1, 480,
				    peaks);
	CHECK(peaks[0] == 0.0f);
	CHECK(track[0] == 0.0f && track[479] == 0.0f);

	/* Unmute fades back to exactly the stored fader value. */
	for (int i = 0; i < 480; i++)
		track[i] = 1.0f;
	master_mix_track_apply_ramp(tracks, 1, gains, on, ramps, 1, 480,
				    peaks);
	CHECK(ramps[0].current == 0.8f);
	CHECK(peaks[0] == 0.8f);
	CHECK(track[479] == 0.8f);
}

static void test_ramp_retarget_mid_fade(void)
{
	float track[480];
	for (int i = 0; i < 240; i++)
		track[i] = 1.0f;
	for (int i = 240; i < 480; i++)
		track[i] = 1.0f;
	float *tracks[1] = {track};
	const float gains[1] = {1.0f};
	const unsigned char muted[1] = {1};
	const unsigned char on[1] = {0};
	float peaks[1] = {0.0f};
	struct master_mix_ramp ramps[1];
	master_mix_ramp_init(&ramps[0], 48000, 1.0f);

	/* Mute halfway, then unmute: continues from 0.5 without a jump. */
	master_mix_track_apply_ramp(tracks, 1, gains, muted, ramps, 1, 240,
				    peaks);
	CHECK_NEAR(ramps[0].current, 0.5f, 1e-5);
	for (int i = 0; i < 480; i++)
		track[i] = 1.0f;
	master_mix_track_apply_ramp(tracks, 1, gains, on, ramps, 1, 1, peaks);
	CHECK_NEAR(track[0], 0.5f + 0.5f / 480.0f, 1e-4);
	CHECK(peaks[0] < 0.51f);
	master_mix_track_apply_ramp(tracks, 1, gains, on, ramps, 1, 479,
				    peaks);
	CHECK(ramps[0].current == 1.0f);
}

static void test_ramp_null_falls_back_to_instant(void)
{
	float track[2] = {0.8f, -0.8f};
	float *tracks[1] = {track};
	const float gains[1] = {0.5f};
	const unsigned char muted[1] = {1};
	float peaks[1] = {1.0f};

	master_mix_track_apply_ramp(tracks, 1, gains, muted, NULL, 1, 2,
				    peaks);
	CHECK(track[0] == 0.0f && track[1] == 0.0f);
	CHECK(peaks[0] == 0.0f);
}

static void test_solo_masks_and_effective_mutes(void)
{
	/* No solo: the stored mutes pass through unchanged. */
	CHECK(master_mix_track_solo_mask(0u, 6) == 0u);
	CHECK(master_mix_track_solo_mask(0xffu, 6) == 0x3fu);
	CHECK(master_mix_track_solo_mask(0xffu, 0) == 0u);
	CHECK(master_mix_track_solo_mask(0x1u, 32) == 0x1u);
	CHECK(!master_mix_track_solo_active(0u, 6));
	CHECK(!master_mix_track_solo_active(0x40u, 6));
	CHECK(master_mix_track_solo_active(0x4u, 6));
	CHECK(master_mix_track_effective_mutes(0u, 0x11u, 6) == 0x11u);
	CHECK(master_mix_track_effective_mutes(0x40u, 0x11u, 6) == 0x11u);

	/* One solo mutes every other track, independent of stored mutes. */
	CHECK(master_mix_track_effective_mutes(0x01u, 0u, 6) == 0x3eu);
	CHECK(master_mix_track_effective_mutes(0x01u, 0x3fu, 6) == 0x3eu);

	/* Multiple solos: every soloed track stays audible and sums. */
	CHECK(master_mix_track_effective_mutes(0x05u, 0x05u, 6) == 0x3au);
	CHECK(master_mix_track_effective_mutes(0x2du, 0u, 6) == 0x12u);

	/* Clearing the solo restores the stored mutes exactly. */
	const unsigned stored = 0x11u;
	const unsigned while_solo = master_mix_track_effective_mutes(0x01u, stored, 6);
	CHECK(while_solo == 0x3eu);
	CHECK(master_mix_track_effective_mutes(0u, stored, 6) == stored);
}

static void test_solo_overrides_mute_and_sums_tracks(void)
{
	/* Track 2 is muted but soloed; tracks 1 and 3 are not soloed.
	 * The soloed track must be audible, the others zero. */
	float t0[2] = {0.2f, -0.2f};
	float t1[2] = {0.4f, -0.4f};
	float t2[2] = {0.1f, -0.1f};
	float *tracks[3] = {t0, t1, t2};
	const float gains[3] = {1.0f, 1.0f, 1.0f};
	const unsigned effective =
		master_mix_track_effective_mutes(0x04u, 0x04u, 3);
	unsigned char muted[3];
	for (int i = 0; i < 3; i++)
		muted[i] = (unsigned char)((effective >> i) & 1u);
	float peaks[3] = {9.0f, 9.0f, 9.0f};

	master_mix_track_apply(tracks, 3, gains, muted, 1, 2, peaks);

	CHECK(t0[0] == 0.0f && t0[1] == 0.0f);
	CHECK(t1[0] == 0.0f && t1[1] == 0.0f);
	CHECK_NEAR(t2[0], 0.1f, 1e-6);
	CHECK_NEAR(t2[1], -0.1f, 1e-6);
	CHECK(peaks[0] == 0.0f && peaks[1] == 0.0f);
	CHECK_NEAR(peaks[2], 0.1f, 1e-6);

	/* Multiple solos: tracks 1 and 3 are soloed, track 1 is stored muted,
	 * and tracks 2, 4 and 5 are not soloed. Effective mutes = 0x1a; the
	 * two soloed tracks pass. */
	t0[0] = 0.2f;
	t0[1] = -0.2f;
	t1[0] = 0.4f;
	t1[1] = -0.4f;
	t2[0] = 0.1f;
	t2[1] = -0.1f;
	float t3[2] = {0.5f, 0.5f};
	float t4[2] = {0.8f, -0.8f};
	float *tracks5[5] = {t0, t1, t2, t3, t4};
	const float gains5[5] = {1.0f, 1.0f, 1.0f, 1.0f, 1.0f};
	const unsigned multi =
		master_mix_track_effective_mutes(0x05u, 0x01u, 5);
	CHECK(multi == 0x1au);
	unsigned char muted5[5];
	for (int i = 0; i < 5; i++)
		muted5[i] = (unsigned char)((multi >> i) & 1u);
	float peaks5[5] = {0};
	master_mix_track_apply(tracks5, 5, gains5, muted5, 1, 2, peaks5);
	CHECK(t0[0] == 0.2f && t0[1] == -0.2f);
	CHECK(t1[0] == 0.0f && t1[1] == 0.0f);
	CHECK(t2[0] == 0.1f && t2[1] == -0.1f);
	CHECK(t3[0] == 0.0f && t3[1] == 0.0f);
	CHECK(t4[0] == 0.0f && t4[1] == 0.0f);
	CHECK_NEAR(peaks5[0], 0.2f, 1e-6);
	CHECK(peaks5[1] == 0.0f);
	CHECK_NEAR(peaks5[2], 0.1f, 1e-6);
}

int main(void)
{
	test_gain_clamp();
	test_apply_gain_and_peak();
	test_mute_zeroes_buffer_and_peak();
	test_stereo_planar_layout();
	test_null_gains_and_muted_fallbacks();
	test_null_and_empty_safety();
	test_zero_gain_and_nan_gain();
	test_ramp_mute_and_unmute();
	test_ramp_retarget_mid_fade();
	test_ramp_null_falls_back_to_instant();
	test_solo_masks_and_effective_mutes();
	test_solo_overrides_mute_and_sums_tracks();

	if (g_failures) {
		fprintf(stderr, "%d of %d checks failed\n", g_failures,
			g_checks);
		return 1;
	}
	printf("ok: %d checks passed\n", g_checks);
	return 0;
}
