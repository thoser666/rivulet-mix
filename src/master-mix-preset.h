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

#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "master-mix-eq.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MASTER_MIX_PRESET_NAME_MAX 64
#define MASTER_MIX_MAX_PRESETS 16
#define MASTER_MIX_PRESET_TRACKS 6

/** One complete mixer state a preset stores. */
struct master_mix_state {
	float gain;
	float monitor_gain;
	bool muted;
	bool limiter;
	float limiter_threshold_db;
	float limiter_release_ms;
	bool compressor;
	float compressor_threshold_db;
	float compressor_ratio;
	float compressor_attack_ms;
	float compressor_release_ms;
	bool ducking;
	int duck_trigger_track;
	int duck_target_track;
	float duck_amount_db;
	bool eq_enabled;
	bool eq_band_enabled[MASTER_MIX_EQ_BANDS];
	float eq_band_frequency_hz[MASTER_MIX_EQ_BANDS];
	float eq_band_gain_db[MASTER_MIX_EQ_BANDS];
	float eq_band_q[MASTER_MIX_EQ_BANDS];
	float track_gain[MASTER_MIX_PRESET_TRACKS];
	bool track_muted[MASTER_MIX_PRESET_TRACKS];
};

struct master_mix_preset {
	char name[MASTER_MIX_PRESET_NAME_MAX];
	struct master_mix_state state;
};

struct master_mix_presets {
	size_t count;
	struct master_mix_preset items[MASTER_MIX_MAX_PRESETS];
};

/** Default mixer state: unity gains, limiter and effects off. */
struct master_mix_state master_mix_state_default(void);

/** Clamps every numeric field into its valid range; NaN falls back to the
 *  default value. NULL is a no-op. */
void master_mix_state_sanitize(struct master_mix_state *state);

/** Empties a preset store. */
void master_mix_presets_init(struct master_mix_presets *presets);

/**
 * Adds a preset, or replaces the state of an existing preset with the same
 * name. The name is trimmed at both ends; an empty name, a name that does
 * not fit or a full store returns NULL. Returns the stored name on success.
 */
const char *master_mix_presets_add(struct master_mix_presets *presets,
				   const char *name,
				   const struct master_mix_state *state);

/** Removes the preset at @p index, shifting later entries down. */
bool master_mix_presets_remove(struct master_mix_presets *presets,
			       size_t index);

/** Finds a preset by trimmed name; returns its index or -1. */
int master_mix_presets_find(const struct master_mix_presets *presets,
			    const char *name);

#ifdef __cplusplus
}
#endif
