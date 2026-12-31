/*
 * Master Audio Mix plugin for OBS Studio - per-track faders and mute
 *
 * Pure helpers for the plugin's track stage, kept free of OBS dependencies so
 * they can be unit-tested standalone.
 *
 * Copyright (C) 2026 Steffen Brumm
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 */

#include <math.h>
#include <string.h>

#include "master-mix-track.h"

float master_mix_track_gain_clamp(float gain)
{
	/* Written as !(gain > 0) so NaN falls through to 0. */
	if (!(gain > 0.0f))
		return 0.0f;
	if (gain > MASTER_MIX_TRACK_GAIN_MAX)
		return MASTER_MIX_TRACK_GAIN_MAX;
	return gain;
}

void master_mix_track_apply(float *tracks[], size_t n_tracks,
			    const float *gains, const unsigned char *muted,
			    int channels, size_t frames, float *peaks_out)
{
	if (!tracks) {
		if (peaks_out) {
			for (size_t t = 0; t < n_tracks; t++)
				peaks_out[t] = 0.0f;
		}
		return;
	}

	for (size_t t = 0; t < n_tracks; t++) {
		float *track = tracks[t];
		if (!track) {
			if (peaks_out)
				peaks_out[t] = 0.0f;
			continue;
		}

		if (channels <= 0 || frames == 0) {
			if (peaks_out)
				peaks_out[t] = 0.0f;
			continue;
		}

		if (muted && muted[t]) {
			memset(track, 0,
			       (size_t)channels * frames * sizeof(float));
			if (peaks_out)
				peaks_out[t] = 0.0f;
			continue;
		}

		const float gain = gains
					   ? master_mix_track_gain_clamp(gains[t])
					   : MASTER_MIX_TRACK_GAIN_DEFAULT;

		float peak = 0.0f;
		const size_t samples = (size_t)channels * frames;
		for (size_t i = 0; i < samples; i++) {
			const float v = track[i] * gain;
			track[i] = v;
			const float a = fabsf(v);
			if (a > peak)
				peak = a;
		}

		if (peaks_out)
			peaks_out[t] = peak;
	}
}

static unsigned track_low_bits(size_t n_tracks)
{
	if (n_tracks == 0)
		return 0u;
	if (n_tracks >= 32)
		return 0xffffffffu;
	return (1u << n_tracks) - 1u;
}

unsigned master_mix_track_solo_mask(unsigned solo_mask, size_t n_tracks)
{
	return solo_mask & track_low_bits(n_tracks);
}

bool master_mix_track_solo_active(unsigned solo_mask, size_t n_tracks)
{
	return master_mix_track_solo_mask(solo_mask, n_tracks) != 0;
}

unsigned master_mix_track_effective_mutes(unsigned solo_mask, unsigned mute_mask,
					  size_t n_tracks)
{
	const unsigned all = track_low_bits(n_tracks);
	const unsigned solos = solo_mask & all;
	if (solos != 0)
		return (~solos) & all;
	return mute_mask & all;
}

void master_mix_track_apply_ramp(float *tracks[], size_t n_tracks,
				 const float *gains, const unsigned char *muted,
				 struct master_mix_ramp *ramps, int channels,
				 size_t frames, float *peaks_out)
{
	if (!tracks) {
		if (peaks_out) {
			for (size_t t = 0; t < n_tracks; t++)
				peaks_out[t] = 0.0f;
		}
		return;
	}

	for (size_t t = 0; t < n_tracks; t++) {
		float *track = tracks[t];
		if (!track) {
			if (peaks_out)
				peaks_out[t] = 0.0f;
			continue;
		}

		if (channels <= 0 || frames == 0) {
			if (peaks_out)
				peaks_out[t] = 0.0f;
			continue;
		}

		const float gain = gains
					   ? master_mix_track_gain_clamp(gains[t])
					   : MASTER_MIX_TRACK_GAIN_DEFAULT;
		const float target = (muted && muted[t]) ? 0.0f : gain;

		if (ramps) {
			master_mix_ramp_set_target(&ramps[t], target);
			const float peak = master_mix_ramp_apply(&ramps[t],
								track, channels,
								frames);
			if (peaks_out)
				peaks_out[t] = peak;
			continue;
		}

		float peak = 0.0f;
		const size_t samples = (size_t)channels * frames;
		for (size_t i = 0; i < samples; i++) {
			const float v = track[i] * target;
			track[i] = v;
			const float a = fabsf(v);
			if (a > peak)
				peak = a;
		}
		if (peaks_out)
			peaks_out[t] = peak;
	}
}
