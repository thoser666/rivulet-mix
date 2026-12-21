/*
 * Master Audio Mix plugin for OBS Studio - master bus compressor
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

#define MASTER_MIX_COMPRESS_DEFAULT_THRESHOLD_DB (-12.0f)
#define MASTER_MIX_COMPRESS_DEFAULT_RATIO 4.0f
#define MASTER_MIX_COMPRESS_DEFAULT_ATTACK_MS 10.0f
#define MASTER_MIX_COMPRESS_DEFAULT_RELEASE_MS 200.0f

/* A feed-forward peak compressor for the master bus.
 *
 * The detector is the maximum absolute sample of all channels per frame,
 * smoothed in dB: rising levels follow the attack time, falling levels the
 * release time. One gain reduction is applied to every channel, so the stereo
 * image does not shift. The settings live in the struct too, so the stage can
 * be re-initialised from the UI thread between blocks; the envelope
 * (envelope_db) belongs to the audio thread.
 */
struct master_mix_compressor {
	float threshold_db;
	float ratio;
	float attack_ms;
	float release_ms;
	/* Smoothed detector level in dB (audio-thread state). */
	float envelope_db;
	/* Per-sample one-pole coefficients derived from the times. */
	float attack;
	float release;
	unsigned sample_rate;
};

/* Prepares a compressor. Out-of-range or NaN arguments fall back to clamped
 * values (or the defaults), and the envelope starts at -120 dB. */
void master_mix_compressor_init(struct master_mix_compressor *c,
				float threshold_db, float ratio, float attack_ms,
				float release_ms, unsigned sample_rate);

/* Resets the detector envelope to silence (no gain reduction). */
void master_mix_compressor_reset(struct master_mix_compressor *c);

/* Compresses @p bus in place (planar float, channel c at bus[c*frames+f]).
 * Returns the strongest gain reduction applied in this block in dB (>= 0). */
float master_mix_compressor_process(struct master_mix_compressor *c,
				    float *bus, int channels, size_t frames);

#ifdef __cplusplus
}
#endif
