/*
 * Master Audio Mix plugin for OBS Studio - auto-ducking envelope
 *
 * Pure signal-processing helper, kept free of OBS dependencies so it can be
 * unit-tested standalone.
 *
 * Copyright (C) 2026 Steffen Brumm
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#pragma once

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Default reduction applied to the ducked target while the trigger is active. */
#define MASTER_MIX_DUCK_DEFAULT_AMOUNT_DB 12.0f

/** Default time for the ducked target to reach the full reduction. */
#define MASTER_MIX_DUCK_DEFAULT_ATTACK_MS 20.0f

/** Default time for the ducked target to return to its normal level. */
#define MASTER_MIX_DUCK_DEFAULT_RELEASE_MS 300.0f

/** Trigger (speech) peak that counts as active: -30 dBFS. */
#define MASTER_MIX_DUCK_TRIGGER_THRESHOLD 0.0316227766f

/**
 * Ducking envelope state. Owned by the audio thread; reset before the first
 * block (master_mix_duck_reset()) when switching ducking on.
 */
struct master_mix_duck {
	/** Maximum reduction in dB (0..30). */
	float amount_db;
	/** Time to reach the full reduction, in milliseconds. */
	float attack_ms;
	/** Time to return to unity, in milliseconds. */
	float release_ms;
	/** Current duck amount, 0 = idle, 1 = full reduction. Audio-thread state. */
	float envelope;
	/** One-pole attack coefficient per sample. */
	float attack;
	/** One-pole release coefficient per sample. */
	float release;
	/** Sample rate the coefficients were derived from. */
	unsigned sample_rate;
};

/**
 * Prepares a ducking envelope. Out-of-range arguments (including NaN) fall
 * back to the defaults above, so a bad settings file cannot mute the target
 * or freeze the envelope. A sample rate of 0 means 48000.
 */
void master_mix_duck_init(struct master_mix_duck *d, float amount_db,
			  float attack_ms, float release_ms,
			  unsigned sample_rate);

/** Sets the envelope back to idle (no reduction). */
void master_mix_duck_reset(struct master_mix_duck *d);

/**
 * Advances the envelope by @p frames samples and returns the linear gain for
 * the ducked target. @p trigger_peak is the peak of the trigger (speech) track
 * in this block; a block above MASTER_MIX_DUCK_TRIGGER_THRESHOLD counts as
 * active. frames == 0 returns the current gain without advancing. NULL safe.
 */
float master_mix_duck_process(struct master_mix_duck *d, float trigger_peak,
			      size_t frames);

#ifdef __cplusplus
}
#endif
