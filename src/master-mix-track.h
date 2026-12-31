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

#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "master-mix-dsp.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MASTER_MIX_TRACK_GAIN_DEFAULT 1.0f
#define MASTER_MIX_TRACK_GAIN_MAX 1.5f

/** Clamps a track gain to [0, 1.5]. A NaN or a negative value becomes 0. */
float master_mix_track_gain_clamp(float gain);

/**
 * Applies each track's fader and mute to its planar capture buffer in place
 * (track t, channel c, frame f at tracks[t][c * frames + f]) and reports the
 * post-gain peak magnitude of every track.
 *
 * A track with muted[t] != 0 is zeroed and reports a peak of 0. A NULL buffer
 * (or a NULL tracks array) is skipped and reports 0. NULL gains mean unity;
 * NULL muted means nothing is muted; NULL peaks_out skips the reporting.
 * channels <= 0 or frames == 0 leaves the buffers untouched and writes zeros
 * for the affected tracks.
 */
void master_mix_track_apply(float *tracks[], size_t n_tracks,
			    const float *gains, const unsigned char *muted,
			    int channels, size_t frames, float *peaks_out);

/**
 * Same as master_mix_track_apply(), but every track's fader and mute go
 * through a gain ramp (one entry in @p ramps per track). A mute fades to
 * exact silence over MASTER_MIX_RAMP_MS, an unmute fades back to the stored
 * fader gain, and a change during a running fade continues from the current
 * gain. NULL ramps keeps the instant behaviour of master_mix_track_apply().
 */
void master_mix_track_apply_ramp(float *tracks[], size_t n_tracks,
				 const float *gains, const unsigned char *muted,
				 struct master_mix_ramp *ramps, int channels,
				 size_t frames, float *peaks_out);

/* Solo logic for the plugin's track stage (no OBS dependency).
 *
 * A solo mask uses bit t for track t (bit 0 = track 1). Bits beyond
 * @p n_tracks are ignored, and n_tracks >= 32 uses all 32 bits.
 */

/** Returns the solo bits that belong to the first @p n_tracks tracks. */
unsigned master_mix_track_solo_mask(unsigned solo_mask, size_t n_tracks);

/** True while at least one valid track is soloed. */
bool master_mix_track_solo_active(unsigned solo_mask, size_t n_tracks);

/**
 * Computes the mute bits the plugin bus must apply for this block.
 *
 * With no active solo the stored @p mute_mask is returned unchanged. With
 * at least one solo the stored mutes are ignored: every non-soloed track is
 * muted and every soloed track is audible (solo overrides its own mute), so
 * multiple soloed tracks sum. Clearing the solo returns exactly the stored
 * mute bits again because this function never changes them.
 */
unsigned master_mix_track_effective_mutes(unsigned solo_mask,
					  unsigned mute_mask,
					  size_t n_tracks);

#ifdef __cplusplus
}
#endif
