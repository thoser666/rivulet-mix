/*
 * Master Audio Mix plugin for OBS Studio - parametric master-bus EQ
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

#include "master-mix-eq.h"

#define EQ_PI 3.14159265358979323846
/* A band at or below this gain is treated as flat and skipped entirely, so
 * 0 dB is bit-transparent instead of passing through a near-identity biquad. */
#define EQ_FLAT_DB 1.0e-6

static float clamp_value(float value, float lo, float hi, float fallback)
{
	if (!(value == value))
		return fallback;
	if (value < lo)
		return lo;
	if (value > hi)
		return hi;
	return value;
}

enum master_mix_eq_band_type master_mix_eq_band_get_type(int band)
{
	if (band <= 0)
		return MASTER_MIX_EQ_LOW_SHELF;
	if (band >= MASTER_MIX_EQ_BANDS - 1)
		return MASTER_MIX_EQ_HIGH_SHELF;
	return MASTER_MIX_EQ_BELL;
}

struct master_mix_eq_band_params master_mix_eq_band_default(int band)
{
	struct master_mix_eq_band_params params;
	memset(&params, 0, sizeof(params));
	params.enabled = true;
	params.gain_db = 0.0f;
	switch (band) {
	case 0:
		params.frequency_hz = 100.0f;
		params.q = MASTER_MIX_EQ_DEFAULT_SLOPE;
		break;
	case 1:
		params.frequency_hz = 250.0f;
		params.q = MASTER_MIX_EQ_DEFAULT_Q;
		break;
	case 2:
		params.frequency_hz = 1000.0f;
		params.q = MASTER_MIX_EQ_DEFAULT_Q;
		break;
	case 3:
		params.frequency_hz = 4000.0f;
		params.q = MASTER_MIX_EQ_DEFAULT_Q;
		break;
	case 4:
		params.frequency_hz = 8000.0f;
		params.q = MASTER_MIX_EQ_DEFAULT_SLOPE;
		break;
	default:
		/* Not a real band: neutral bell, only used by the helpers when
		 * called with an invalid index. */
		params.frequency_hz = 1000.0f;
		params.q = MASTER_MIX_EQ_DEFAULT_Q;
		break;
	}
	return params;
}

void master_mix_eq_band_sanitize(int band,
				 struct master_mix_eq_band_params *band_params)
{
	if (!band_params)
		return;

	const struct master_mix_eq_band_params defaults =
		master_mix_eq_band_default(band);
	if (band < 0 || band >= MASTER_MIX_EQ_BANDS) {
		/* Keep a neutral band: in range, no NaN. */
		band_params->frequency_hz = clamp_value(
			band_params->frequency_hz, MASTER_MIX_EQ_FREQ_MIN,
			MASTER_MIX_EQ_FREQ_MAX, defaults.frequency_hz);
		band_params->gain_db = clamp_value(
			band_params->gain_db, MASTER_MIX_EQ_GAIN_MIN_DB,
			MASTER_MIX_EQ_GAIN_MAX_DB, 0.0f);
		band_params->q = clamp_value(
			band_params->q, MASTER_MIX_EQ_Q_MIN,
			MASTER_MIX_EQ_Q_MAX, defaults.q);
		return;
	}

	band_params->frequency_hz = clamp_value(
		band_params->frequency_hz, MASTER_MIX_EQ_FREQ_MIN,
		MASTER_MIX_EQ_FREQ_MAX, defaults.frequency_hz);
	band_params->gain_db = clamp_value(
		band_params->gain_db, MASTER_MIX_EQ_GAIN_MIN_DB,
		MASTER_MIX_EQ_GAIN_MAX_DB, 0.0f);
	if (master_mix_eq_band_get_type(band) == MASTER_MIX_EQ_BELL) {
		band_params->q = clamp_value(
			band_params->q, MASTER_MIX_EQ_Q_MIN,
			MASTER_MIX_EQ_Q_MAX, MASTER_MIX_EQ_DEFAULT_Q);
	} else {
		band_params->q = clamp_value(
			band_params->q, MASTER_MIX_EQ_SLOPE_MIN,
			MASTER_MIX_EQ_SLOPE_MAX, MASTER_MIX_EQ_DEFAULT_SLOPE);
	}
}

/* Computes the normalised biquad coefficients of one band (RBJ cookbook). */
static void compute_band(struct master_mix_eq *eq, int band, unsigned rate)
{
	const struct master_mix_eq_band_params p = eq->params[band];
	const enum master_mix_eq_band_type type = master_mix_eq_band_get_type(band);

	double f0 = (double)p.frequency_hz;
	const double max_f = 0.49 * (double)rate;
	if (f0 > max_f)
		f0 = max_f;
	if (f0 < 1.0)
		f0 = 1.0;

	const double A = pow(10.0, (double)p.gain_db / 40.0);
	const double w0 = 2.0 * EQ_PI * f0 / (double)rate;
	const double cosw = cos(w0);
	const double sinw = sin(w0);

	double alpha;
	if (type == MASTER_MIX_EQ_BELL) {
		alpha = sinw / (2.0 * (double)p.q);
	} else {
		/* Shelf slope S stored in the q field (0.1..1.0). */
		double radicand =
			(A + 1.0 / A) * (1.0 / (double)p.q - 1.0) + 2.0;
		if (radicand < 0.0)
			radicand = 0.0;
		alpha = sinw / 2.0 * sqrt(radicand);
	}

	double b0, b1, b2, a0, a1, a2;
	if (type == MASTER_MIX_EQ_BELL) {
		b0 = 1.0 + alpha * A;
		b1 = -2.0 * cosw;
		b2 = 1.0 - alpha * A;
		a0 = 1.0 + alpha / A;
		a1 = -2.0 * cosw;
		a2 = 1.0 - alpha / A;
	} else if (type == MASTER_MIX_EQ_LOW_SHELF) {
		const double k = 2.0 * sqrt(A) * alpha;
		b0 = A * ((A + 1.0) - (A - 1.0) * cosw + k);
		b1 = 2.0 * A * ((A - 1.0) - (A + 1.0) * cosw);
		b2 = A * ((A + 1.0) - (A - 1.0) * cosw - k);
		a0 = (A + 1.0) + (A - 1.0) * cosw + k;
		a1 = -2.0 * ((A - 1.0) + (A + 1.0) * cosw);
		a2 = (A + 1.0) + (A - 1.0) * cosw - k;
	} else {
		const double k = 2.0 * sqrt(A) * alpha;
		b0 = A * ((A + 1.0) + (A - 1.0) * cosw + k);
		b1 = -2.0 * A * ((A - 1.0) + (A + 1.0) * cosw);
		b2 = A * ((A + 1.0) + (A - 1.0) * cosw - k);
		a0 = (A + 1.0) - (A - 1.0) * cosw + k;
		a1 = 2.0 * ((A - 1.0) - (A + 1.0) * cosw);
		a2 = (A + 1.0) - (A - 1.0) * cosw - k;
	}

	if (!(a0 != 0.0) || !isfinite(a0)) {
		/* Should not happen after sanitising; keep the band transparent
		 * instead of writing NaN into the stream. */
		eq->b0[band] = 1.0;
		eq->b1[band] = 0.0;
		eq->b2[band] = 0.0;
		eq->a1[band] = 0.0;
		eq->a2[band] = 0.0;
		return;
	}
	eq->b0[band] = b0 / a0;
	eq->b1[band] = b1 / a0;
	eq->b2[band] = b2 / a0;
	eq->a1[band] = a1 / a0;
	eq->a2[band] = a2 / a0;
}

void master_mix_eq_init(struct master_mix_eq *eq,
			const struct master_mix_eq_band_params *bands,
			unsigned sample_rate)
{
	if (!eq)
		return;
	memset(eq, 0, sizeof(*eq));
	if (sample_rate == 0)
		sample_rate = 48000;
	eq->sample_rate = sample_rate;
	for (int i = 0; i < MASTER_MIX_EQ_BANDS; i++) {
		eq->params[i] = bands ? bands[i]
				      : master_mix_eq_band_default(i);
		master_mix_eq_band_sanitize(i, &eq->params[i]);
		compute_band(eq, i, sample_rate);
	}
}

void master_mix_eq_reset(struct master_mix_eq *eq)
{
	if (!eq)
		return;
	memset(eq->z1, 0, sizeof(eq->z1));
	memset(eq->z2, 0, sizeof(eq->z2));
}

void master_mix_eq_process(struct master_mix_eq *eq, float *bus, int channels,
			   size_t frames)
{
	if (!eq || !bus || channels <= 0 || frames == 0)
		return;
	int active_channels = channels;
	if (active_channels > MASTER_MIX_EQ_MAX_CHANNELS)
		active_channels = MASTER_MIX_EQ_MAX_CHANNELS;

	for (int band = 0; band < MASTER_MIX_EQ_BANDS; band++) {
		const struct master_mix_eq_band_params *p = &eq->params[band];
		if (!p->enabled)
			continue;
		if (fabsf(p->gain_db) <= EQ_FLAT_DB)
			continue;

		const double b0 = eq->b0[band];
		const double b1 = eq->b1[band];
		const double b2 = eq->b2[band];
		const double a1 = eq->a1[band];
		const double a2 = eq->a2[band];

		for (int c = 0; c < active_channels; c++) {
			double z1 = eq->z1[band][c];
			double z2 = eq->z2[band][c];
			float *plane = bus + (size_t)c * frames;
			for (size_t i = 0; i < frames; i++) {
				const double x = (double)plane[i];
				const double y = b0 * x + z1;
				z1 = b1 * x - a1 * y + z2;
				z2 = b2 * x - a2 * y;
				plane[i] = (float)y;
			}
			eq->z1[band][c] = z1;
			eq->z2[band][c] = z2;
		}
	}
}
