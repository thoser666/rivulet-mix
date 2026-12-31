/*
 * Master Audio Mix plugin for OBS Studio - cough / privacy dip
 *
 * Pure gain stage with a smooth fade. No OBS types.
 *
 * Copyright (C) 2026 Steffen Brumm
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#include <math.h>
#include <string.h>

#include "master-mix-dip.h"

float master_mix_dip_clamp_fade_ms(float ms)
{
	/* Written so NaN falls through to the default. */
	if (!(ms > 0.0f))
		return MASTER_MIX_DIP_DEFAULT_FADE_MS;
	if (ms < MASTER_MIX_DIP_MIN_FADE_MS)
		return MASTER_MIX_DIP_MIN_FADE_MS;
	if (ms > MASTER_MIX_DIP_MAX_FADE_MS)
		return MASTER_MIX_DIP_MAX_FADE_MS;
	return ms;
}

float master_mix_dip_gain_from_level(float db, bool full_mute)
{
	if (full_mute)
		return 0.0f;
	if (db != db) /* NaN falls back to the default */
		db = MASTER_MIX_DIP_DEFAULT_DB;
	if (db < MASTER_MIX_DIP_MIN_DB)
		db = MASTER_MIX_DIP_MIN_DB;
	if (db > MASTER_MIX_DIP_MAX_DB)
		db = MASTER_MIX_DIP_MAX_DB;
	return powf(10.0f, db / 20.0f);
}

/* Recomputes the ramp length for the current sample rate and fade time.
 * A running ramp keeps its current gain, target and smooth step by restarting
 * the remaining distance over the new duration. */
static void dip_update_ramp_length(struct master_mix_dip *dip)
{
	unsigned samples = (unsigned)((double)dip->sample_rate * dip->fade_ms /
				      1000.0 + 0.5);
	if (samples == 0)
		samples = 1;
	dip->ramp.ramp_samples = samples;
	if (dip->ramp.remaining > 0) {
		const float delta = dip->ramp.target - dip->ramp.current;
		if (delta == 0.0f) {
			dip->ramp.remaining = 0;
			dip->ramp.step = 0.0f;
		} else {
			dip->ramp.remaining = samples;
			dip->ramp.step = delta / (float)samples;
		}
	}
}

static void dip_refresh_target(struct master_mix_dip *dip)
{
	const float target = master_mix_dip_down(dip) ? dip->level_gain : 1.0f;
	master_mix_ramp_set_target(&dip->ramp, target);
}

void master_mix_dip_init(struct master_mix_dip *dip, unsigned sample_rate,
			 float fade_ms)
{
	if (!dip)
		return;
	memset(dip, 0, sizeof(*dip));
	if (sample_rate == 0)
		sample_rate = 48000;
	dip->sample_rate = sample_rate;
	dip->fade_ms = master_mix_dip_clamp_fade_ms(fade_ms);
	dip->level_gain = master_mix_dip_gain_from_level(
		MASTER_MIX_DIP_DEFAULT_DB, false);
	master_mix_ramp_init(&dip->ramp, sample_rate, 1.0f);
	dip_update_ramp_length(dip);
}

void master_mix_dip_set_held(struct master_mix_dip *dip, bool held)
{
	if (!dip || dip->cough_held == held)
		return;
	dip->cough_held = held;
	dip_refresh_target(dip);
}

void master_mix_dip_set_privacy(struct master_mix_dip *dip, bool latched)
{
	if (!dip || dip->privacy_latched == latched)
		return;
	dip->privacy_latched = latched;
	dip_refresh_target(dip);
}

void master_mix_dip_toggle_privacy(struct master_mix_dip *dip)
{
	if (!dip)
		return;
	dip->privacy_latched = !dip->privacy_latched;
	dip_refresh_target(dip);
}

bool master_mix_dip_down(const struct master_mix_dip *dip)
{
	return dip && (dip->cough_held || dip->privacy_latched);
}

bool master_mix_dip_is_privacy(const struct master_mix_dip *dip)
{
	return dip && dip->privacy_latched;
}

float master_mix_dip_target(const struct master_mix_dip *dip)
{
	return dip ? dip->ramp.target : 1.0f;
}

float master_mix_dip_current(const struct master_mix_dip *dip)
{
	return dip ? dip->ramp.current : 1.0f;
}

void master_mix_dip_set_level(struct master_mix_dip *dip, float db,
			      bool full_mute)
{
	if (!dip)
		return;
	const float gain = master_mix_dip_gain_from_level(db, full_mute);
	if (dip->level_gain == gain)
		return;
	dip->level_gain = gain;
	dip_refresh_target(dip);
}

void master_mix_dip_set_fade_ms(struct master_mix_dip *dip, float fade_ms)
{
	if (!dip)
		return;
	const float clamped = master_mix_dip_clamp_fade_ms(fade_ms);
	if (dip->fade_ms == clamped)
		return;
	dip->fade_ms = clamped;
	dip_update_ramp_length(dip);
}

void master_mix_dip_process(struct master_mix_dip *dip, float *bus,
			    int channels, size_t frames)
{
	if (!dip || !bus || channels <= 0 || frames == 0)
		return;
	(void)master_mix_ramp_apply(&dip->ramp, bus, channels, frames);
}
