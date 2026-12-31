/*
 * Master Audio Mix plugin for OBS Studio - mixer presets
 *
 * Pure preset store for the mixer state, kept free of OBS dependencies so
 * it can be unit-tested standalone.
 *
 * Copyright (C) 2026 Steffen Brumm
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#include <ctype.h>
#include <math.h>
#include <string.h>

#include "master-mix-preset.h"

static float clampf(float value, float lo, float hi)
{
	if (value < lo)
		return lo;
	if (value > hi)
		return hi;
	return value;
}

static float sanitize_float(float value, float fallback, float lo, float hi)
{
	if (isnan(value))
		return fallback;
	return clampf(value, lo, hi);
}

static int sanitize_int(int value, int lo, int hi)
{
	if (value < lo)
		return lo;
	if (value > hi)
		return hi;
	return value;
}

struct master_mix_state master_mix_state_default(void)
{
	struct master_mix_state state;
	memset(&state, 0, sizeof(state));

	state.gain = 1.0f;
	state.monitor_gain = 1.0f;
	state.muted = false;
	state.limiter = false;
	state.limiter_threshold_db = -1.0f;
	state.limiter_release_ms = 100.0f;
	state.compressor = false;
	state.compressor_threshold_db = -12.0f;
	state.compressor_ratio = 4.0f;
	state.compressor_attack_ms = 10.0f;
	state.compressor_release_ms = 200.0f;
	state.ducking = false;
	state.duck_trigger_track = 0;
	state.duck_target_track = 1;
	state.duck_amount_db = 12.0f;
	state.eq_enabled = false;
	for (int i = 0; i < MASTER_MIX_EQ_BANDS; i++) {
		const struct master_mix_eq_band_params band =
			master_mix_eq_band_default(i);
		state.eq_band_enabled[i] = band.enabled;
		state.eq_band_frequency_hz[i] = band.frequency_hz;
		state.eq_band_gain_db[i] = band.gain_db;
		state.eq_band_q[i] = band.q;
	}
	for (int i = 0; i < MASTER_MIX_PRESET_TRACKS; i++) {
		state.track_gain[i] = 1.0f;
		state.track_muted[i] = false;
	}
	return state;
}

void master_mix_state_sanitize(struct master_mix_state *state)
{
	if (!state)
		return;

	const struct master_mix_state defaults = master_mix_state_default();

	state->gain = sanitize_float(state->gain, defaults.gain, 0.0f, 1.5f);
	state->monitor_gain = sanitize_float(state->monitor_gain,
					     defaults.monitor_gain, 0.0f, 1.0f);
	state->limiter_threshold_db =
		sanitize_float(state->limiter_threshold_db,
			       defaults.limiter_threshold_db, -20.0f, 0.0f);
	state->limiter_release_ms =
		sanitize_float(state->limiter_release_ms,
			       defaults.limiter_release_ms, 10.0f, 1000.0f);
	state->compressor_threshold_db =
		sanitize_float(state->compressor_threshold_db,
			       defaults.compressor_threshold_db, -60.0f, 0.0f);
	state->compressor_ratio = sanitize_float(
		state->compressor_ratio, defaults.compressor_ratio, 1.0f, 20.0f);
	state->compressor_attack_ms =
		sanitize_float(state->compressor_attack_ms,
			       defaults.compressor_attack_ms, 0.1f, 200.0f);
	state->compressor_release_ms =
		sanitize_float(state->compressor_release_ms,
			       defaults.compressor_release_ms, 1.0f, 2000.0f);
	state->duck_trigger_track =
					sanitize_int(state->duck_trigger_track, 0,
				     MASTER_MIX_PRESET_TRACKS - 1);
	state->duck_target_track =
					sanitize_int(state->duck_target_track, 0,
				     MASTER_MIX_PRESET_TRACKS - 1);
	state->duck_amount_db = sanitize_float(state->duck_amount_db,
					       defaults.duck_amount_db, 0.0f,
					       30.0f);
	for (int i = 0; i < MASTER_MIX_EQ_BANDS; i++) {
		struct master_mix_eq_band_params band;
		band.enabled = state->eq_band_enabled[i];
		band.frequency_hz = state->eq_band_frequency_hz[i];
		band.gain_db = state->eq_band_gain_db[i];
		band.q = state->eq_band_q[i];
		master_mix_eq_band_sanitize(i, &band);
		state->eq_band_enabled[i] = band.enabled;
		state->eq_band_frequency_hz[i] = band.frequency_hz;
		state->eq_band_gain_db[i] = band.gain_db;
		state->eq_band_q[i] = band.q;
	}
	for (int i = 0; i < MASTER_MIX_PRESET_TRACKS; i++) {
		state->track_gain[i] = sanitize_float(
			state->track_gain[i], defaults.track_gain[i], 0.0f,
			1.5f);
	}
}

void master_mix_presets_init(struct master_mix_presets *presets)
{
	if (!presets)
		return;
	memset(presets, 0, sizeof(*presets));
}

/* Returns the trimmed span of @p name without modifying it. NULL or an empty
 * result yields NULL. */
static const char *trim_span(const char *name, size_t *length)
{
	if (!name)
		return NULL;
	while (*name && isspace((unsigned char)*name))
		name++;
	const char *end = name + strlen(name);
	while (end > name && isspace((unsigned char)end[-1]))
		end--;
	*length = (size_t)(end - name);
	return *length ? name : NULL;
}

const char *master_mix_presets_add(struct master_mix_presets *presets,
				   const char *name,
				   const struct master_mix_state *state)
{
	if (!presets || !state)
		return NULL;

	size_t length = 0;
	const char *trimmed = trim_span(name, &length);
	if (!trimmed)
		return NULL;
	if (length > MASTER_MIX_PRESET_NAME_MAX - 1)
		return NULL;

	struct master_mix_state clean = *state;
	master_mix_state_sanitize(&clean);

	/* Same name replaces the stored state. */
	for (size_t i = 0; i < presets->count; i++) {
		if (strlen(presets->items[i].name) == length &&
		    memcmp(presets->items[i].name, trimmed, length) == 0) {
			presets->items[i].state = clean;
			return presets->items[i].name;
		}
	}

	if (presets->count >= MASTER_MIX_MAX_PRESETS)
		return NULL;

	struct master_mix_preset *preset = &presets->items[presets->count];
	memcpy(preset->name, trimmed, length);
	preset->name[length] = '\0';
	preset->state = clean;
	presets->count++;
	return preset->name;
}

bool master_mix_presets_remove(struct master_mix_presets *presets,
			       size_t index)
{
	if (!presets || index >= presets->count)
		return false;

	for (size_t i = index; i + 1 < presets->count; i++)
		presets->items[i] = presets->items[i + 1];
	presets->count--;
	memset(&presets->items[presets->count], 0, sizeof(*presets->items));
	return true;
}

int master_mix_presets_find(const struct master_mix_presets *presets,
			    const char *name)
{
	if (!presets)
		return -1;

	size_t length = 0;
	const char *trimmed = trim_span(name, &length);
	if (!trimmed)
		return -1;

	for (size_t i = 0; i < presets->count; i++) {
		if (strlen(presets->items[i].name) == length &&
		    memcmp(presets->items[i].name, trimmed, length) == 0)
			return (int)i;
	}
	return -1;
}
