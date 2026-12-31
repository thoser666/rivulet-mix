/*
 * Master Audio Mix plugin for OBS Studio - cough / privacy dip
 *
 * A separate master-bus gain stage with a smooth fade for a held cough
 * button/hotkey and a latching privacy mute. Kept free of OBS dependencies so
 * it can be unit-tested standalone. The stage never changes the master fader,
 * the limiter/compressor settings, presets or saved active state.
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

#include "master-mix-dsp.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Default dip level in dB and allowed range. */
#define MASTER_MIX_DIP_DEFAULT_DB (-20.0f)
#define MASTER_MIX_DIP_MIN_DB (-60.0f)
#define MASTER_MIX_DIP_MAX_DB (0.0f)

/** Default fade time in milliseconds and allowed range. */
#define MASTER_MIX_DIP_DEFAULT_FADE_MS 80.0f
#define MASTER_MIX_DIP_MIN_FADE_MS 20.0f
#define MASTER_MIX_DIP_MAX_FADE_MS 500.0f

/** Dip state. The controls are UI-thread state; the ramp is owned by the
 *  audio thread and never jumps between two samples. */
struct master_mix_dip {
	struct master_mix_ramp ramp;
	bool cough_held;
	bool privacy_latched;
	/** Linear target gain while the bus is dipped (0 = full mute). */
	float level_gain;
	unsigned sample_rate;
	float fade_ms;
};

/** Clamps the fade time to the allowed range; NaN or non-positive values
 *  fall back to the default. */
float master_mix_dip_clamp_fade_ms(float ms);

/** Linear gain for the dip level: 0 for full mute, otherwise the clamped
 *  dB value (NaN falls back to the default -20 dB). */
float master_mix_dip_gain_from_level(float db, bool full_mute);

/** Prepares the stage at unity (not dipped), with the given fade time. */
void master_mix_dip_init(struct master_mix_dip *dip, unsigned sample_rate,
			 float fade_ms);

/** Sets the held cough flag (true while the button/hotkey is down). */
void master_mix_dip_set_held(struct master_mix_dip *dip, bool held);

/** Sets the latching privacy flag. */
void master_mix_dip_set_privacy(struct master_mix_dip *dip, bool latched);

/** Toggles the latching privacy flag. */
void master_mix_dip_toggle_privacy(struct master_mix_dip *dip);

/** True while either mode asks for the dip (held or latched). */
bool master_mix_dip_down(const struct master_mix_dip *dip);

/** True while the latch requests the dip (privacy mode). */
bool master_mix_dip_is_privacy(const struct master_mix_dip *dip);

/** What the stage is ramping to (the dip gain while down, else unity). */
float master_mix_dip_target(const struct master_mix_dip *dip);

/** Gain the stage applies right now (1 = not dipped, 0 = full mute). */
float master_mix_dip_current(const struct master_mix_dip *dip);

/** Changes the dip level. A change while down retargets the running ramp
 *  without a jump. */
void master_mix_dip_set_level(struct master_mix_dip *dip, float db,
			      bool full_mute);

/** Changes the fade time. A running ramp keeps its current gain and
 *  continues with the new duration. */
void master_mix_dip_set_fade_ms(struct master_mix_dip *dip, float fade_ms);

/** Applies the ramped dip gain to a planar bus in place. Unity leaves the
 *  bus untouched. */
void master_mix_dip_process(struct master_mix_dip *dip, float *bus,
			    int channels, size_t frames);

#ifdef __cplusplus
}
#endif
