/*
 * Master Audio Mix plugin for OBS Studio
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
 *
 * You should have received a copy of the GNU General Public License along
 * with this program. If not, see <https://www.gnu.org/licenses/>
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MASTER_MIX_MAX_TRACKS 6

/** Level snapshot shared between the audio thread (writer) and the
 *  UI thread (reader). */
struct master_mix_levels {
	/** True once the audio callback delivered its first block. */
	bool active;

	/** Post-fader master peak (after master gain/mute, clamped), 0..1. */
	float peak;

	/** Slowly decaying peak hold of the post-fader peak. */
	float peak_hold;

	/** Pre-fader master peak (the real mixed signal, unclamped).
	 *  This is the value to watch for clipping of the actual output. */
	float pre_peak;

	/** True when the pre-fader mix exceeded 0 dBFS in the last block. */
	bool clipping;

	/** Peak level of each of the 6 output track mixes. */
	float track_peaks[MASTER_MIX_MAX_TRACKS];
};

/** Initialises the master bus. Must be called after the plugin's source
 *  type has been registered. Returns false on failure. */
bool master_mix_init(void);

/** Tears down the master bus. */
void master_mix_shutdown(void);

/** Controls (call from the UI thread). */

/** Linear master gain, 0.0 .. 1.5 (150 %). Default 1.0. */
void master_mix_set_gain(float gain);
float master_mix_get_gain(void);

void master_mix_set_muted(bool muted);
bool master_mix_get_muted(void);

/** Routes the master bus through OBS audio monitoring
 *  (OBS Settings > Audio > Monitoring Device). */
void master_mix_set_monitoring(bool enabled);
bool master_mix_get_monitoring(void);

/** Resets the held peak level. */
void master_mix_reset_peak_hold(void);

/** Selects the audio device the master bus is played back on.
 *  Pass NULL or "" to disable direct device output (the bus then only
 *  reaches OBS' own audio monitoring / the "Master Audio Mix" source).
 *  "default" selects the system default render endpoint; otherwise pass
 *  an id from obs_enum_audio_monitoring_devices. */
void master_mix_set_output_device(const char *device_id);
const char *master_mix_get_output_device(void);

/** "Trim All Sources" mode: the master fader additionally scales the
 *  volume of every source that is routed to an output track
 *  (actual = base * gain), so the fader affects the real stream/record
 *  mix. Base volumes are tracked via each source's "volume" signal and
 *  restored when the mode is disabled. While active, the master bus gain
 *  is fixed at 1.0 so the meter reports the real (trimmed) mix. */
void master_mix_set_trim_mode(bool enabled);
bool master_mix_get_trim_mode(void);

/** Returns true while the plugin-owned bus source exists. Used to reject
 *  user attempts to create additional instances of the source. */
bool master_mix_has_source(void);

/** Telemetry (call from the UI thread). */
void master_mix_get_levels(struct master_mix_levels *out);

/**
 * Persists the master fader (gain), mute, monitoring and output device
 * to the current OBS profile as a JSON file
 * ("<profile-path>/master-audio-mix.json"). Call from the UI thread.
 */
void master_mix_save_settings(void);

/**
 * Restores gain, mute, monitoring and output device from the current
 * OBS profile. Missing values keep their defaults (gain 1.0, unmuted,
 * monitoring off, no device). Call from the UI thread; the bus must be
 * initialised.
 */
void master_mix_load_settings(void);

/** Releases the cached profile path (call once on module unload). */
void master_mix_free_settings(void);

#ifdef __cplusplus
}
#endif
