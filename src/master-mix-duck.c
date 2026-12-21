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

#include <math.h>

#include "master-mix-duck.h"

static float clamp_amount(float amount_db)
{
	if (!(amount_db >= 0.0f) || amount_db > 30.0f)
		return MASTER_MIX_DUCK_DEFAULT_AMOUNT_DB;
	return amount_db;
}

static float clamp_attack(float attack_ms)
{
	if (!(attack_ms >= 1.0f) || attack_ms > 100.0f)
		return MASTER_MIX_DUCK_DEFAULT_ATTACK_MS;
	return attack_ms;
}

static float clamp_release(float release_ms)
{
	if (!(release_ms >= 10.0f) || release_ms > 2000.0f)
		return MASTER_MIX_DUCK_DEFAULT_RELEASE_MS;
	return release_ms;
}

static float one_pole(float ms, unsigned sample_rate)
{
	const float tau = ms * 0.001f * (float)sample_rate;
	return 1.0f - expf(-1.0f / tau);
}

void master_mix_duck_init(struct master_mix_duck *d, float amount_db,
			  float attack_ms, float release_ms,
			  unsigned sample_rate)
{
	if (!d)
		return;

	if (sample_rate == 0)
		sample_rate = 48000;

	d->amount_db = clamp_amount(amount_db);
	d->attack_ms = clamp_attack(attack_ms);
	d->release_ms = clamp_release(release_ms);
	d->attack = one_pole(d->attack_ms, sample_rate);
	d->release = one_pole(d->release_ms, sample_rate);
	d->sample_rate = sample_rate;
	d->envelope = 0.0f;
}

void master_mix_duck_reset(struct master_mix_duck *d)
{
	if (d)
		d->envelope = 0.0f;
}

float master_mix_duck_process(struct master_mix_duck *d, float trigger_peak,
			      size_t frames)
{
	if (!d)
		return 1.0f;

	/* Keep the state usable even if the struct was not initialised. */
	const float amount_db = clamp_amount(d->amount_db);
	if (!(d->attack > 0.0f) || d->attack > 1.0f)
		d->attack = one_pole(clamp_attack(d->attack_ms),
				     d->sample_rate ? d->sample_rate : 48000);
	if (!(d->release > 0.0f) || d->release > 1.0f)
		d->release = one_pole(clamp_release(d->release_ms),
				      d->sample_rate ? d->sample_rate : 48000);
	if (!(d->envelope >= 0.0f) || d->envelope > 1.0f)
		d->envelope = 0.0f;

	/* NaN compares false, so it counts as an inactive trigger. */
	const int active =
		trigger_peak > MASTER_MIX_DUCK_TRIGGER_THRESHOLD ? 1 : 0;
	const float target = active ? 1.0f : 0.0f;
	const float coeff = active ? d->attack : d->release;

	for (size_t i = 0; i < frames; i++)
		d->envelope += (target - d->envelope) * coeff;

	if (d->envelope < 0.0f)
		d->envelope = 0.0f;
	else if (d->envelope > 1.0f)
		d->envelope = 1.0f;

	const float reduction_db = amount_db * d->envelope;
	return powf(10.0f, -reduction_db / 20.0f);
}
