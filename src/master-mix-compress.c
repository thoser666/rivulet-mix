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

#include <math.h>
#include <string.h>

#include "master-mix-compress.h"

static float clampf(float value, float lo, float hi, float fallback)
{
	if (isnan(value))
		return fallback;
	if (value < lo)
		return lo;
	if (value > hi)
		return hi;
	return value;
}

void master_mix_compressor_init(struct master_mix_compressor *c,
				float threshold_db, float ratio, float attack_ms,
				float release_ms, unsigned sample_rate)
{
	if (!c)
		return;

	if (sample_rate == 0)
		sample_rate = 48000;

	c->threshold_db = clampf(threshold_db, -60.0f, 0.0f,
				 MASTER_MIX_COMPRESS_DEFAULT_THRESHOLD_DB);
	c->ratio = clampf(ratio, 1.0f, 20.0f,
			  MASTER_MIX_COMPRESS_DEFAULT_RATIO);
	/* A ratio of exactly 1 is valid and simply means no compression. */
	if (ratio <= 0.0f)
		c->ratio = MASTER_MIX_COMPRESS_DEFAULT_RATIO;
	c->attack_ms = clampf(attack_ms, 0.1f, 200.0f,
			      MASTER_MIX_COMPRESS_DEFAULT_ATTACK_MS);
	c->release_ms = clampf(release_ms, 1.0f, 2000.0f,
			       MASTER_MIX_COMPRESS_DEFAULT_RELEASE_MS);
	c->sample_rate = sample_rate;

	const float attack_tau = c->attack_ms * 0.001f * (float)sample_rate;
	const float release_tau = c->release_ms * 0.001f * (float)sample_rate;
	c->attack = 1.0f - expf(-1.0f / attack_tau);
	c->release = 1.0f - expf(-1.0f / release_tau);
	c->envelope_db = -120.0f;
}

void master_mix_compressor_reset(struct master_mix_compressor *c)
{
	if (c)
		c->envelope_db = -120.0f;
}

float master_mix_compressor_process(struct master_mix_compressor *c,
				    float *bus, int channels, size_t frames)
{
	if (!c || !bus || channels <= 0 || frames == 0)
		return 0.0f;

	/* Sanitize coefficients and settings in case the struct was
	 * hand-edited, created before init or the sample rate changed. */
	if (c->sample_rate == 0)
		c->sample_rate = 48000;
	if (!(c->ratio >= 1.0f))
		c->ratio = MASTER_MIX_COMPRESS_DEFAULT_RATIO;
	if (c->ratio > 20.0f)
		c->ratio = 20.0f;
	if (isnan(c->threshold_db))
		c->threshold_db = MASTER_MIX_COMPRESS_DEFAULT_THRESHOLD_DB;
	if (c->threshold_db > 0.0f)
		c->threshold_db = 0.0f;
	if (c->threshold_db < -60.0f)
		c->threshold_db = -60.0f;
	if (!(c->attack > 0.0f) || c->attack > 1.0f ||
	    isnan(c->attack)) {
		const float tau = (c->attack_ms > 0.0f ? c->attack_ms
						       : MASTER_MIX_COMPRESS_DEFAULT_ATTACK_MS) *
				  0.001f * (float)c->sample_rate;
		c->attack = 1.0f - expf(-1.0f / tau);
	}
	if (!(c->release > 0.0f) || c->release > 1.0f ||
	    isnan(c->release)) {
		const float tau =
			(c->release_ms > 0.0f
				 ? c->release_ms
				 : MASTER_MIX_COMPRESS_DEFAULT_RELEASE_MS) *
			0.001f * (float)c->sample_rate;
		c->release = 1.0f - expf(-1.0f / tau);
	}
	if (!(c->envelope_db >= -120.0f) || c->envelope_db > 60.0f ||
	    isnan(c->envelope_db))
		c->envelope_db = -120.0f;

	const float slope = 1.0f - 1.0f / c->ratio;
	float max_reduction = 0.0f;

	for (size_t f = 0; f < frames; f++) {
		float peak = 0.0f;
		for (int ch = 0; ch < channels; ch++) {
			const float a =
				fabsf(bus[(size_t)ch * frames + f]);
			if (a > peak)
				peak = a;
		}

		const float level_db =
			peak > 1e-6f ? 20.0f * log10f(peak) : -120.0f;
		const float coeff = level_db > c->envelope_db ? c->attack
							      : c->release;
		c->envelope_db += (level_db - c->envelope_db) * coeff;

		float reduction_db =
			c->envelope_db > c->threshold_db
				? (c->envelope_db - c->threshold_db) * slope
				: 0.0f;
		if (reduction_db < 0.0f)
			reduction_db = 0.0f;
		if (reduction_db > max_reduction)
			max_reduction = reduction_db;

		const float gain =
			reduction_db > 0.0f
				? powf(10.0f, -reduction_db / 20.0f)
				: 1.0f;
		if (gain != 1.0f) {
			for (int ch = 0; ch < channels; ch++)
				bus[(size_t)ch * frames + f] *= gain;
		}
	}

	return max_reduction;
}
