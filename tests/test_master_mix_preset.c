/*
 * Unit tests for the preset store (src/master-mix-preset.c)
 *
 * Pure data, no OBS dependency - run with CTest.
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

#include "master-mix-preset.h"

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

static void test_defaults(void)
{
	const struct master_mix_state s = master_mix_state_default();

	CHECK_NEAR(s.gain, 1.0, 1e-6);
	CHECK_NEAR(s.monitor_gain, 1.0, 1e-6);
	CHECK(!s.muted);
	CHECK(!s.limiter);
	CHECK_NEAR(s.limiter_threshold_db, -1.0, 1e-6);
	CHECK_NEAR(s.limiter_release_ms, 100.0, 1e-6);
	CHECK(!s.compressor);
	CHECK_NEAR(s.compressor_threshold_db, -12.0, 1e-6);
	CHECK_NEAR(s.compressor_ratio, 4.0, 1e-6);
	CHECK_NEAR(s.compressor_attack_ms, 10.0, 1e-6);
	CHECK_NEAR(s.compressor_release_ms, 200.0, 1e-6);
	CHECK(!s.ducking);
	CHECK(s.duck_trigger_track == 0);
	CHECK(s.duck_target_track == 1);
	CHECK_NEAR(s.duck_amount_db, 12.0, 1e-6);
	CHECK(!s.eq_enabled);
	for (int i = 0; i < MASTER_MIX_EQ_BANDS; i++) {
		const struct master_mix_eq_band_params band =
			master_mix_eq_band_default(i);
		CHECK(s.eq_band_enabled[i] == band.enabled);
		CHECK_NEAR(s.eq_band_frequency_hz[i], band.frequency_hz, 1e-4);
		CHECK_NEAR(s.eq_band_gain_db[i], band.gain_db, 1e-6);
		CHECK_NEAR(s.eq_band_q[i], band.q, 1e-5);
	}
	for (int i = 0; i < MASTER_MIX_PRESET_TRACKS; i++) {
		CHECK_NEAR(s.track_gain[i], 1.0, 1e-6);
		CHECK(!s.track_muted[i]);
	}
}

static void test_sanitize_clamps(void)
{
	struct master_mix_state s = master_mix_state_default();
	s.gain = 9.0f;
	s.monitor_gain = 2.0f;
	s.muted = true;
	s.limiter = true;
	s.limiter_threshold_db = -40.0f;
	s.limiter_release_ms = 5000.0f;
	s.compressor = true;
	s.compressor_threshold_db = 5.0f;
	s.compressor_ratio = 0.5f;
	s.compressor_attack_ms = 0.0f;
	s.compressor_release_ms = 9000.0f;
	s.ducking = true;
	s.duck_trigger_track = -3;
	s.duck_target_track = 9;
	s.duck_amount_db = 90.0f;
	s.track_gain[0] = -1.0f;
	s.track_gain[5] = 2.0f;
	s.track_muted[2] = true;
	s.eq_enabled = true;
	s.eq_band_enabled[2] = false;
	s.eq_band_frequency_hz[0] = 1.0f;
	s.eq_band_frequency_hz[2] = 99999.0f;
	s.eq_band_gain_db[2] = 99.0f;
	s.eq_band_q[2] = 50.0f;
	s.eq_band_q[0] = 5.0f;

	master_mix_state_sanitize(&s);

	CHECK_NEAR(s.gain, 1.5, 1e-6);
	CHECK_NEAR(s.monitor_gain, 1.0, 1e-6);
	CHECK(s.muted);
	CHECK(s.limiter);
	CHECK_NEAR(s.limiter_threshold_db, -20.0, 1e-6);
	CHECK_NEAR(s.limiter_release_ms, 1000.0, 1e-6);
	CHECK(s.compressor);
	CHECK_NEAR(s.compressor_threshold_db, 0.0, 1e-6);
	CHECK_NEAR(s.compressor_ratio, 1.0, 1e-6);
	CHECK_NEAR(s.compressor_attack_ms, 0.1, 1e-6);
	CHECK_NEAR(s.compressor_release_ms, 2000.0, 1e-6);
	CHECK(s.ducking);
	CHECK(s.duck_trigger_track == 0);
	CHECK(s.duck_target_track == 5);
	CHECK_NEAR(s.duck_amount_db, 30.0, 1e-6);
	CHECK(s.eq_enabled);
	CHECK(!s.eq_band_enabled[2]);
	CHECK_NEAR(s.eq_band_frequency_hz[0], 20.0, 1e-4);
	CHECK_NEAR(s.eq_band_frequency_hz[2], 20000.0, 1e-3);
	CHECK_NEAR(s.eq_band_gain_db[2], 12.0, 1e-5);
	CHECK_NEAR(s.eq_band_q[2], 10.0, 1e-5);
	CHECK_NEAR(s.eq_band_q[0], 1.0, 1e-5);
	CHECK_NEAR(s.track_gain[0], 0.0, 1e-6);
	CHECK_NEAR(s.track_gain[5], 1.5, 1e-6);
	CHECK(s.track_muted[2]);
}

static void test_sanitize_nan_falls_back(void)
{
	struct master_mix_state s = master_mix_state_default();
	s.gain = NAN;
	s.monitor_gain = NAN;
	s.limiter_threshold_db = NAN;
	s.limiter_release_ms = NAN;
	s.compressor_threshold_db = NAN;
	s.compressor_ratio = NAN;
	s.compressor_attack_ms = NAN;
	s.compressor_release_ms = NAN;
	s.duck_amount_db = NAN;
	s.eq_band_frequency_hz[1] = NAN;
	s.eq_band_gain_db[1] = NAN;
	s.eq_band_q[1] = NAN;
	s.eq_band_q[4] = NAN;
	s.track_gain[3] = NAN;

	master_mix_state_sanitize(&s);

	CHECK_NEAR(s.gain, 1.0, 1e-6);
	CHECK_NEAR(s.monitor_gain, 1.0, 1e-6);
	CHECK_NEAR(s.limiter_threshold_db, -1.0, 1e-6);
	CHECK_NEAR(s.limiter_release_ms, 100.0, 1e-6);
	CHECK_NEAR(s.compressor_threshold_db, -12.0, 1e-6);
	CHECK_NEAR(s.compressor_ratio, 4.0, 1e-6);
	CHECK_NEAR(s.compressor_attack_ms, 10.0, 1e-6);
	CHECK_NEAR(s.compressor_release_ms, 200.0, 1e-6);
	CHECK_NEAR(s.duck_amount_db, 12.0, 1e-6);
	CHECK_NEAR(s.eq_band_frequency_hz[1], 250.0, 1e-4);
	CHECK_NEAR(s.eq_band_gain_db[1], 0.0, 1e-6);
	CHECK_NEAR(s.eq_band_q[1], 1.0, 1e-6);
	CHECK_NEAR(s.eq_band_q[4], MASTER_MIX_EQ_DEFAULT_SLOPE, 1e-5);
	CHECK_NEAR(s.track_gain[3], 1.0, 1e-6);

	master_mix_state_sanitize(NULL); /* must not crash */
}

static void test_add_find_replace(void)
{
	struct master_mix_presets presets;
	master_mix_presets_init(&presets);
	CHECK(presets.count == 0);

	struct master_mix_state a = master_mix_state_default();
	a.gain = 0.5f;
	const char *name =
		master_mix_presets_add(&presets, "  Talk  ", &a);
	CHECK(name != NULL);
	CHECK(strcmp(name, "Talk") == 0);
	CHECK(presets.count == 1);
	CHECK(strcmp(presets.items[0].name, "Talk") == 0);
	CHECK_NEAR(presets.items[0].state.gain, 0.5, 1e-6);

	struct master_mix_state b = master_mix_state_default();
	b.gain = 1.2f;
	master_mix_presets_add(&presets, "Game", &b);
	CHECK(presets.count == 2);
	CHECK(master_mix_presets_find(&presets, "Talk") == 0);
	CHECK(master_mix_presets_find(&presets, "  Game  ") == 1);
	CHECK(master_mix_presets_find(&presets, "Missing") == -1);
	CHECK(master_mix_presets_find(&presets, "") == -1);
	CHECK(master_mix_presets_find(&presets, NULL) == -1);
	CHECK(master_mix_presets_find(NULL, "Talk") == -1);

	/* Same name replaces without moving the entry. */
	struct master_mix_state c = master_mix_state_default();
	c.gain = 0.8f;
	const char *again =
		master_mix_presets_add(&presets, "Talk", &c);
	CHECK(again != NULL);
	CHECK(strcmp(again, "Talk") == 0);
	CHECK(presets.count == 2);
	CHECK(master_mix_presets_find(&presets, "Talk") == 0);
	CHECK_NEAR(presets.items[0].state.gain, 0.8, 1e-6);
	CHECK_NEAR(presets.items[1].state.gain, 1.2, 1e-6);

	/* Added state is sanitized. */
	struct master_mix_state wild = master_mix_state_default();
	wild.gain = 10.0f;
	wild.eq_band_gain_db[2] = 99.0f;
	wild.eq_band_q[2] = 50.0f;
	master_mix_presets_add(&presets, "Wild", &wild);
	CHECK_NEAR(presets.items[2].state.gain, 1.5, 1e-6);
	CHECK_NEAR(presets.items[2].state.eq_band_gain_db[2], 12.0, 1e-5);
	CHECK_NEAR(presets.items[2].state.eq_band_q[2], 10.0, 1e-5);
}

static void test_names_and_limits(void)
{
	struct master_mix_presets presets;
	master_mix_presets_init(&presets);
	const struct master_mix_state state = master_mix_state_default();

	CHECK(master_mix_presets_add(&presets, NULL, &state) == NULL);
	CHECK(master_mix_presets_add(&presets, "   ", &state) == NULL);
	CHECK(master_mix_presets_add(&presets, "", &state) == NULL);
	CHECK(master_mix_presets_add(&presets, "X", NULL) == NULL);
	CHECK(master_mix_presets_add(NULL, "X", &state) == NULL);

	char too_long[MASTER_MIX_PRESET_NAME_MAX + 8];
	memset(too_long, 'a', MASTER_MIX_PRESET_NAME_MAX);
	too_long[MASTER_MIX_PRESET_NAME_MAX] = '\0';
	CHECK(master_mix_presets_add(&presets, too_long, &state) == NULL);
	CHECK(presets.count == 0);

	/* Exactly NAME_MAX - 1 characters fit. */
	char longest[MASTER_MIX_PRESET_NAME_MAX];
	memset(longest, 'b', MASTER_MIX_PRESET_NAME_MAX - 1);
	longest[MASTER_MIX_PRESET_NAME_MAX - 1] = '\0';
	const char *stored =
		master_mix_presets_add(&presets, longest, &state);
	CHECK(stored != NULL);
	CHECK(strlen(stored) == MASTER_MIX_PRESET_NAME_MAX - 1);

	/* Fill the store. */
	for (int i = 1; i < MASTER_MIX_MAX_PRESETS; i++) {
		char name[16];
		snprintf(name, sizeof(name), "Preset %d", i);
		CHECK(master_mix_presets_add(&presets, name, &state) != NULL);
	}
	CHECK(presets.count == MASTER_MIX_MAX_PRESETS);
	CHECK(master_mix_presets_add(&presets, "One too many", &state) ==
	      NULL);

	/* Replacing an existing name still works in a full store. */
	struct master_mix_state changed = master_mix_state_default();
	changed.gain = 0.25f;
	CHECK(master_mix_presets_add(&presets, "Preset 3", &changed) != NULL);
	CHECK(presets.count == MASTER_MIX_MAX_PRESETS);
	CHECK_NEAR(presets.items[master_mix_presets_find(&presets, "Preset 3")]
			   .state.gain,
		   0.25, 1e-6);
}

static void test_remove(void)
{
	struct master_mix_presets presets;
	master_mix_presets_init(&presets);
	const struct master_mix_state state = master_mix_state_default();

	master_mix_presets_add(&presets, "A", &state);
	master_mix_presets_add(&presets, "B", &state);
	master_mix_presets_add(&presets, "C", &state);

	CHECK(!master_mix_presets_remove(&presets, 3));
	CHECK(!master_mix_presets_remove(&presets, 99));
	CHECK(master_mix_presets_remove(&presets, 1));
	CHECK(presets.count == 2);
	CHECK(strcmp(presets.items[0].name, "A") == 0);
	CHECK(strcmp(presets.items[1].name, "C") == 0);
	CHECK(master_mix_presets_find(&presets, "B") == -1);
	CHECK(master_mix_presets_find(&presets, "C") == 1);

	CHECK(master_mix_presets_remove(&presets, 0));
	CHECK(presets.count == 1);
	CHECK(strcmp(presets.items[0].name, "C") == 0);

	CHECK(master_mix_presets_remove(&presets, 0));
	CHECK(presets.count == 0);
	CHECK(master_mix_presets_find(&presets, "C") == -1);

	CHECK(!master_mix_presets_remove(&presets, 0));
	CHECK(!master_mix_presets_remove(NULL, 0));
}

int main(void)
{
	test_defaults();
	test_sanitize_clamps();
	test_sanitize_nan_falls_back();
	test_add_find_replace();
	test_names_and_limits();
	test_remove();

	if (g_failures) {
		fprintf(stderr, "%d of %d checks failed\n", g_failures,
			g_checks);
		return 1;
	}
	printf("preset: %d checks passed\n", g_checks);
	return 0;
}
