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
/* master_mix_dsp_sum / clamp / peak (the limiter path)                    */
/* ---------------------------------------------------------------------- */

static void test_sum_leaves_the_bus_unclamped(void)
{
	const float t0[2] = {1.6f, -1.2f};
	const float *mixes[1] = {t0};
	float bus[2];
	float pre = 0.0f, post = 0.0f;

	master_mix_dsp_sum(bus, mixes, 1, 1, 2, 1.0f, &pre, &post);

	CHECK_NEAR(pre, 1.6f, 1e-6);
	CHECK_NEAR(post, 1.6f, 1e-6);
	CHECK_NEAR(bus[0], 1.6f, 1e-6);
	CHECK_NEAR(bus[1], -1.2f, 1e-6);

	master_mix_dsp_clamp(bus, 1, 2);
	CHECK_NEAR(bus[0], 1.0f, 1e-6);
	CHECK_NEAR(bus[1], -1.0f, 1e-6);
	CHECK_NEAR(master_mix_dsp_peak(bus, 1, 2), 1.0f, 1e-6);
}

static void test_sum_without_mixes_is_silence(void)
{
	float bus[2] = {1.0f, 1.0f};
	float pre = 0.0f, post = 0.0f;

	master_mix_dsp_sum(bus, NULL, 0, 1, 2, 1.0f, &pre, &post);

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
/* master_mix_limiter_*                                                    */
/* ---------------------------------------------------------------------- */

static void test_limiter_below_threshold_is_untouched(void)
{
	struct master_mix_limiter limiter;
	master_mix_limiter_init(&limiter, 0.5f, 100.0f, 48000);

	float bus[2] = {0.4f, -0.25f};

	CHECK_NEAR(master_mix_limiter_process(&limiter, bus, 1, 2), 0.0f,
		   1e-6);
	CHECK_NEAR(bus[0], 0.4f, 1e-6);
	CHECK_NEAR(bus[1], -0.25f, 1e-6);
}

static void test_limiter_instant_attack_limits_every_sample(void)
{
	struct master_mix_limiter limiter;
	master_mix_limiter_init(&limiter, 0.5f, 100.0f, 48000);

	/* 2.0 -> gain 0.25; -4.0 -> gain 0.125 (instant attack); 1.0 then
	 * releases a hair instead of jumping back to unity. */
	float bus[3] = {2.0f, -4.0f, 1.0f};
	const float reduction = master_mix_limiter_process(&limiter, bus, 1, 3);

	CHECK_NEAR(reduction, -20.0f * log10f(0.125f), 0.01);
	CHECK_NEAR(bus[0], 0.5f, 1e-6);
	CHECK_NEAR(bus[1], -0.5f, 1e-6);
	CHECK(bus[2] >= 0.125f && bus[2] < 0.126f);
}

static void test_limiter_keeps_the_stereo_image(void)
{
	struct master_mix_limiter limiter;
	master_mix_limiter_init(&limiter, 0.5f, 100.0f, 48000);

	/* One gain for both channels: the louder channel sets it, the quieter
	 * one keeps its relative level. */
	float bus[2] = {1.0f, 0.5f};

	master_mix_limiter_process(&limiter, bus, 2, 1);
	CHECK_NEAR(bus[0], 0.5f, 1e-6);
	CHECK_NEAR(bus[1], 0.25f, 1e-6);
}

static void test_limiter_release_recovers(void)
{
	struct master_mix_limiter limiter;
	master_mix_limiter_init(&limiter, 0.5f, 100.0f, 48000);

	float loud = 2.0f;
	master_mix_limiter_process(&limiter, &loud, 1, 1);
	CHECK_NEAR(limiter.gain, 0.25f, 1e-6);

	/* One time constant of silence (100 ms = 4800 samples at 48 kHz): the
	 * gain is back to 1 - (1 - 0.25) / e. */
	float quiet[4800];
	memset(quiet, 0, sizeof(quiet));
	master_mix_limiter_process(&limiter, quiet, 1, 4800);

	CHECK(limiter.gain > 0.25f);
	CHECK_NEAR(limiter.gain, 1.0f - 0.75f * expf(-1.0f), 0.01);
}

static void test_limiter_survives_bad_arguments(void)
{
	struct master_mix_limiter limiter;

	/* Out-of-range setup falls back to the defaults. */
	master_mix_limiter_init(&limiter, 0.0f, -5.0f, 0);
	CHECK_NEAR(limiter.threshold, MASTER_MIX_LIMITER_THRESHOLD, 1e-6);
	CHECK(limiter.release > 0.0f && limiter.release < 1.0f);
	CHECK_NEAR(limiter.gain, 1.0f, 1e-6);

	/* No frames, no limiter, no bus: nothing happens and nothing crashes. */
	float bus[1] = {2.0f};
	CHECK_NEAR(master_mix_limiter_process(&limiter, bus, 1, 0), 0.0f,
		   1e-6);
	CHECK_NEAR(bus[0], 2.0f, 1e-6);
	CHECK_NEAR(master_mix_limiter_process(NULL, bus, 1, 1), 0.0f, 1e-6);
	CHECK_NEAR(master_mix_limiter_process(&limiter, NULL, 1, 1), 0.0f,
		   1e-6);
	CHECK_NEAR(master_mix_limiter_process(&limiter, bus, 0, 1), 0.0f,
		   1e-6);

	/* An envelope that was never initialised must not mute the bus. */
	limiter.gain = 0.0f;
	master_mix_limiter_process(&limiter, bus, 1, 1);
	CHECK_NEAR(bus[0], MASTER_MIX_LIMITER_THRESHOLD, 1e-4);

	master_mix_limiter_reset(&limiter);
	CHECK_NEAR(limiter.gain, 1.0f, 1e-6);
}

/* ---------------------------------------------------------------------- */
/* master_mix_dsp_apply_gain (monitor volume)                              */
/* ---------------------------------------------------------------------- */

static void test_apply_gain_scales_in_place(void)
{
	/* Unity leaves the bus untouched, half volume halves every sample. */
	float bus[4] = {1.0f, -0.5f, 0.25f, 0.0f};
	const float original[4] = {1.0f, -0.5f, 0.25f, 0.0f};

	master_mix_dsp_apply_gain(bus, 1, 4, 1.0f);
	CHECK(memcmp(bus, original, sizeof(bus)) == 0);

	master_mix_dsp_apply_gain(bus, 1, 4, 0.5f);
	CHECK_NEAR(bus[0], 0.5f, 1e-6);
	CHECK_NEAR(bus[1], -0.25f, 1e-6);
	CHECK_NEAR(bus[2], 0.125f, 1e-6);
	CHECK_NEAR(bus[3], 0.0f, 1e-6);

	/* Zero is a monitor mute, and it has to reach every channel. */
	float stereo[4] = {0.8f, -0.8f, 0.4f, -0.4f};
	master_mix_dsp_apply_gain(stereo, 2, 2, 0.0f);
	CHECK(stereo[0] == 0.0f && stereo[1] == 0.0f && stereo[2] == 0.0f &&
	      stereo[3] == 0.0f);
}

static void test_apply_gain_survives_bad_arguments(void)
{
	/* No bus, no channels, no frames: nothing is touched, nothing crashes. */
	float bus[2] = {0.5f, -0.5f};
	master_mix_dsp_apply_gain(NULL, 1, 2, 0.5f);
	master_mix_dsp_apply_gain(bus, 0, 2, 0.5f);
	master_mix_dsp_apply_gain(bus, 1, 0, 0.5f);
	CHECK(bus[0] == 0.5f && bus[1] == -0.5f);
}

/* ---------------------------------------------------------------------- */
/* Monitor volume: the playback order and the slider mapping               */
/* ---------------------------------------------------------------------- */

static void test_monitor_volume_follows_the_documented_order(void)
{
	/* The audio thread does: sum -> compressor -> limiter -> chain peak
	 * (clipping check) -> clamp -> level snapshot -> monitor volume ->
	 * playback. A hot mix therefore gets a limited bus, and turning the
	 * monitor volume down changes the playback only, never the meter and
	 * never the limiter's protection. */
	const float t0[2] = {1.5f, -1.5f};
	const float *mixes[1] = {t0};
	float bus[2];
	float pre = 0.0f, post = 0.0f;
	struct master_mix_limiter limiter;

	master_mix_dsp_sum(bus, mixes, 1, 1, 2, 1.0f, &pre, &post);
	CHECK_NEAR(pre, 1.5f, 1e-6);   /* the real mix, kept for reference */
	CHECK_NEAR(bus[0], 1.5f, 1e-6); /* unclamped, so the limiter sees it */

	master_mix_limiter_init(&limiter, 0.5f, 100.0f, 48000);
	master_mix_limiter_process(&limiter, bus, 1, 2);
	master_mix_dsp_clamp(bus, 1, 2);
	/* Instant attack: the first frame lands exactly on the threshold.
	 * The second one releases a hair (0.02 %), which is the one-pole
	 * release and not a leak past the threshold. */
	CHECK_NEAR(bus[0], 0.5f, 1e-6);
	CHECK(fabsf(bus[1]) > 0.5f && fabsf(bus[1]) < 0.5005f);

	const float metered = master_mix_dsp_peak(bus, 1, 2);
	CHECK(metered < 0.5005f); /* the limiter held the hot mix */

	/* Half monitor volume: the playback halves, the snapshot does not
	 * change, and the playback can never be louder than the metered bus. */
	master_mix_dsp_apply_gain(bus, 1, 2, 0.5f);
	CHECK_NEAR(bus[0], 0.25f, 1e-6);
	CHECK_NEAR(fabsf(bus[1]), metered * 0.5f, 1e-6);
	CHECK(master_mix_dsp_peak(bus, 1, 2) <= metered);
}

static void test_monitor_gain_from_percent(void)
{
	/* The two ends of the slider, and the range clamp that keeps a
	 * persisted or dragged-out value from becoming a boost. */
	CHECK_NEAR(master_mix_dsp_monitor_gain_from_percent(0), 0.0f, 1e-6);
	CHECK_NEAR(master_mix_dsp_monitor_gain_from_percent(50), 0.5f, 1e-6);
	CHECK_NEAR(master_mix_dsp_monitor_gain_from_percent(100), 1.0f, 1e-6);
	CHECK_NEAR(master_mix_dsp_monitor_gain_from_percent(-40), 0.0f, 1e-6);
	CHECK_NEAR(master_mix_dsp_monitor_gain_from_percent(250), 1.0f, 1e-6);
}

static void test_monitor_gain_from_percent_is_monotonic(void)
{
	/* Every step of the slider has to be audible: no dead zone at the
	 * bottom, no gap, and never more than the mastered bus. */
	float last = -1.0f;
	for (int percent = 0; percent <= 100; percent += 10) {
		const float gain =
			master_mix_dsp_monitor_gain_from_percent(percent);
		CHECK(gain > last);
		CHECK(gain >= 0.0f && gain <= 1.0f);
		last = gain;
	}
}

static void test_monitor_gain_from_percent_end_to_end(void)
{
	const float original[4] = {0.75f, -0.5f, 0.25f, -0.125f};
	float bus[4];

	/* 100 % is the bus itself, byte for byte. */
	memcpy(bus, original, sizeof(bus));
	master_mix_dsp_apply_gain(bus, 1, 4,
				  master_mix_dsp_monitor_gain_from_percent(100));
	CHECK(memcmp(bus, original, sizeof(bus)) == 0);

	/* 50 % is exactly half. */
	master_mix_dsp_apply_gain(bus, 1, 4,
				  master_mix_dsp_monitor_gain_from_percent(50));
	CHECK_NEAR(bus[0], 0.375f, 1e-6);
	CHECK_NEAR(bus[3], -0.0625f, 1e-6);

	/* 0 % is silence, not a tiny rest that would still reach the
	 * headphones. */
	master_mix_dsp_apply_gain(bus, 1, 4,
				  master_mix_dsp_monitor_gain_from_percent(0));
	CHECK(bus[0] == 0.0f && bus[1] == 0.0f && bus[2] == 0.0f &&
	      bus[3] == 0.0f);
}

/* ---------------------------------------------------------------------- */
/* master_mix_ramp_* (de-zippering)                                        */
/* ---------------------------------------------------------------------- */

static void test_ramp_length_and_step_size(void)
{
	struct master_mix_ramp ramp;
	master_mix_ramp_init(&ramp, 48000, 1.0f);
	CHECK(ramp.ramp_samples == 480); /* 10 ms at 48 kHz */
	CHECK_NEAR(ramp.current, 1.0f, 1e-6);
	CHECK(!master_mix_ramp_active(&ramp));

	float bus[480];
	for (int i = 0; i < 480; i++)
		bus[i] = 1.0f;

	master_mix_ramp_set_target(&ramp, 0.5f);
	CHECK(master_mix_ramp_active(&ramp));
	CHECK(ramp.remaining == 480);
	master_mix_ramp_apply(&ramp, bus, 1, 480);

	/* One linear ramp over the full 480 samples, target reached exactly. */
	CHECK(!master_mix_ramp_active(&ramp));
	CHECK(ramp.current == 0.5f);
	CHECK(bus[479] == 0.5f);
	CHECK_NEAR(bus[0], 1.0f - 0.5f / 480.0f, 1e-6);
	for (int i = 1; i < 480; i++) {
		const float delta = fabsf(bus[i] - bus[i - 1]);
		CHECK(delta <= 0.5f / 480.0f + 1e-5f);
	}
}

static void test_ramp_retarget_mid_fade(void)
{
	struct master_mix_ramp ramp;
	master_mix_ramp_init(&ramp, 48000, 1.0f);
	float bus[480];
	for (int i = 0; i < 480; i++)
		bus[i] = 1.0f;

	master_mix_ramp_set_target(&ramp, 0.0f);
	master_mix_ramp_apply(&ramp, bus, 1, 240);
	CHECK_NEAR(ramp.current, 0.5f, 1e-5);
	CHECK(master_mix_ramp_active(&ramp));

	/* Reverse mid-fade: continues from the current gain, a full new ramp. */
	master_mix_ramp_set_target(&ramp, 1.0f);
	CHECK(ramp.remaining == 480);
	float first = 1.0f;
	master_mix_ramp_apply(&ramp, &first, 1, 1);
	CHECK_NEAR(first, 0.5f + 0.5f / 480.0f, 1e-5);
	for (int i = 0; i < 479; i++)
		bus[i] = 1.0f;
	master_mix_ramp_apply(&ramp, bus, 1, 479);
	CHECK(!master_mix_ramp_active(&ramp));
	CHECK(ramp.current == 1.0f);
	CHECK(bus[478] == 1.0f);
}

static void test_ramp_exact_mute_and_unmute_endpoints(void)
{
	struct master_mix_ramp ramp;
	master_mix_ramp_init(&ramp, 48000, 0.8f);
	float bus[480];
	for (int i = 0; i < 480; i++)
		bus[i] = 1.0f;

	/* Mute reaches exact silence. */
	master_mix_ramp_set_target(&ramp, 0.0f);
	master_mix_ramp_apply(&ramp, bus, 1, 480);
	CHECK(ramp.current == 0.0f);
	CHECK(bus[479] == 0.0f);
	for (int i = 0; i < 480; i++)
		bus[i] = 1.0f;
	master_mix_ramp_apply(&ramp, bus, 1, 480);
	for (int i = 0; i < 480; i++)
		CHECK(bus[i] == 0.0f);

	/* Unmute returns exactly to the stored fader value. */
	for (int i = 0; i < 480; i++)
		bus[i] = 1.0f;
	master_mix_ramp_set_target(&ramp, 0.8f);
	master_mix_ramp_apply(&ramp, bus, 1, 480);
	CHECK(ramp.current == 0.8f);
	CHECK(bus[479] == 0.8f);
}

static void test_ramp_unity_pass_through_and_reset(void)
{
	struct master_mix_ramp ramp;
	master_mix_ramp_init(&ramp, 48000, 1.0f);

	float bus[4] = {0.75f, -0.5f, 0.25f, -0.125f};
	const float original[4] = {0.75f, -0.5f, 0.25f, -0.125f};
	master_mix_ramp_set_target(&ramp, 1.0f);
	master_mix_ramp_apply(&ramp, bus, 1, 4);
	CHECK(memcmp(bus, original, sizeof(bus)) == 0);

	/* Snap (first block after init or profile load) applies the target from
	 * the first sample, with no fade-in. */
	master_mix_ramp_set_target(&ramp, 0.25f);
	master_mix_ramp_reset(&ramp, 0.25f);
	for (int i = 0; i < 4; i++)
		bus[i] = 1.0f;
	master_mix_ramp_apply(&ramp, bus, 1, 4);
	for (int i = 0; i < 4; i++)
		CHECK(bus[i] == 0.25f);

	/* A steady non-unity gain is applied without a ramp. */
	for (int i = 0; i < 4; i++)
		bus[i] = 1.0f;
	master_mix_ramp_apply(&ramp, bus, 1, 4);
	for (int i = 0; i < 4; i++)
		CHECK(bus[i] == 0.25f);
}

static void test_ramp_sanitises_targets_and_survives_bad_arguments(void)
{
	struct master_mix_ramp ramp;
	master_mix_ramp_init(&ramp, 0, 1.0f);
	CHECK(ramp.ramp_samples == 480); /* sample rate 0 falls back to 48 kHz */

	master_mix_ramp_set_target(&ramp, NAN);
	CHECK(ramp.target == 0.0f);
	master_mix_ramp_set_target(&ramp, -2.0f);
	CHECK(ramp.target == 0.0f);
	master_mix_ramp_set_target(&ramp, 99.0f);
	CHECK(ramp.target == MASTER_MIX_RAMP_GAIN_MAX);
	master_mix_ramp_set_target(&ramp, INFINITY);
	CHECK(ramp.target == MASTER_MIX_RAMP_GAIN_MAX);

	master_mix_ramp_init(&ramp, 48000, NAN);
	CHECK(ramp.current == 0.0f);

	master_mix_ramp_init(NULL, 48000, 1.0f);
	master_mix_ramp_reset(NULL, 0.5f);
	master_mix_ramp_set_target(NULL, 0.5f);
	CHECK(!master_mix_ramp_active(NULL));
	float bus[2] = {0.5f, -0.5f};
	CHECK(master_mix_ramp_apply(NULL, bus, 1, 2) == 0.0f);
	CHECK(master_mix_ramp_apply(&ramp, NULL, 1, 2) == 0.0f);
	CHECK(master_mix_ramp_apply(&ramp, bus, 0, 2) == 0.0f);
	CHECK(master_mix_ramp_apply(&ramp, bus, 1, 0) == 0.0f);
	CHECK(bus[0] == 0.5f && bus[1] == -0.5f);
}

static void test_ramp_is_stereo_linked(void)
{
	struct master_mix_ramp ramp;
	master_mix_ramp_init(&ramp, 48000, 1.0f);
	master_mix_ramp_set_target(&ramp, 0.0f);
	/* Planar stereo: 4 frames, channel 0 then channel 1. */
	float bus[8] = {1.0f, 1.0f, 1.0f, 1.0f, 0.5f, 0.5f, 0.5f, 0.5f};
	master_mix_ramp_apply(&ramp, bus, 2, 4);
	for (int f = 0; f < 4; f++) {
		const float left = 1.0f - (float)(f + 1) / 480.0f;
		CHECK_NEAR(bus[f], left, 1e-5);
		CHECK_NEAR(bus[4 + f], left * 0.5f, 1e-5);
	}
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
	test_sum_leaves_the_bus_unclamped();
	test_sum_without_mixes_is_silence();
	test_peak_hold_rise_and_decay();
	test_peak_hold_equal_peak_no_decay();
	test_limiter_below_threshold_is_untouched();
	test_limiter_instant_attack_limits_every_sample();
	test_limiter_keeps_the_stereo_image();
	test_limiter_release_recovers();
	test_limiter_survives_bad_arguments();
	test_apply_gain_scales_in_place();
	test_apply_gain_survives_bad_arguments();
	test_monitor_volume_follows_the_documented_order();
	test_monitor_gain_from_percent();
	test_monitor_gain_from_percent_is_monotonic();
	test_monitor_gain_from_percent_end_to_end();
	test_ramp_length_and_step_size();
	test_ramp_retarget_mid_fade();
	test_ramp_exact_mute_and_unmute_endpoints();
	test_ramp_unity_pass_through_and_reset();
	test_ramp_sanitises_targets_and_survives_bad_arguments();
	test_ramp_is_stereo_linked();

	printf("%d checks, %d failures\n", g_checks, g_failures);
	return g_failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
