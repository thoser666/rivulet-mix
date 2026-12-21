/*
 * Master Audio Mix plugin for OBS Studio - loudness and peak measurement
 *
 * Pure measurement helpers, kept free of OBS dependencies so they can be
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
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "master-mix-loudness.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* ITU-R BS.1770 K-weighting parameters (48 kHz reference values, evaluated
 * at the actual sample rate with the RBJ cookbook formulas). */
static const double kShelfFreq = 1681.974450955533;
static const double kShelfGainDb = 3.999843853973347;
static const double kShelfQ = 0.7071752369554196;
static const double kHighpassFreq = 38.13547087602444;
static const double kHighpassQ = 0.5003270373238773;

#define LUFS_OFFSET (-0.691)

static void init_biquads(struct master_mix_loudness_meter *m)
{
	const double sr = (double)m->sample_rate;
	const double w0_shelf = 2.0 * M_PI * kShelfFreq / sr;
	const double cos_shelf = cos(w0_shelf);
	const double sin_shelf = sin(w0_shelf);
	const double a_shelf = pow(10.0, kShelfGainDb / 40.0);
	const double alpha_shelf = sin_shelf / (2.0 * kShelfQ);
	const double sqrt_a = sqrt(a_shelf);

	double b0 = a_shelf * ((a_shelf + 1.0) +
			       (a_shelf - 1.0) * cos_shelf +
			       2.0 * sqrt_a * alpha_shelf);
	double b1 = -2.0 * a_shelf *
		    ((a_shelf - 1.0) + (a_shelf + 1.0) * cos_shelf);
	double b2 = a_shelf * ((a_shelf + 1.0) +
			       (a_shelf - 1.0) * cos_shelf -
			       2.0 * sqrt_a * alpha_shelf);
	double a0 = (a_shelf + 1.0) - (a_shelf - 1.0) * cos_shelf +
		    2.0 * sqrt_a * alpha_shelf;
	double a1 = 2.0 * ((a_shelf - 1.0) - (a_shelf + 1.0) * cos_shelf);
	double a2 = (a_shelf + 1.0) - (a_shelf - 1.0) * cos_shelf -
		    2.0 * sqrt_a * alpha_shelf;

	m->hs_b0 = b0 / a0;
	m->hs_b1 = b1 / a0;
	m->hs_b2 = b2 / a0;
	m->hs_a1 = a1 / a0;
	m->hs_a2 = a2 / a0;

	const double w0_hp = 2.0 * M_PI * kHighpassFreq / sr;
	const double cos_hp = cos(w0_hp);
	const double sin_hp = sin(w0_hp);
	const double alpha_hp = sin_hp / (2.0 * kHighpassQ);

	b0 = (1.0 + cos_hp) / 2.0;
	b1 = -(1.0 + cos_hp);
	b2 = (1.0 + cos_hp) / 2.0;
	a0 = 1.0 + alpha_hp;
	a1 = -2.0 * cos_hp;
	a2 = 1.0 - alpha_hp;

	m->hp_b0 = b0 / a0;
	m->hp_b1 = b1 / a0;
	m->hp_b2 = b2 / a0;
	m->hp_a1 = a1 / a0;
	m->hp_a2 = a2 / a0;
}

void master_mix_loudness_init(struct master_mix_loudness_meter *m,
			      unsigned sample_rate, int channels)
{
	if (!m)
		return;

	memset(m, 0, sizeof(*m));
	if (sample_rate == 0)
		sample_rate = 48000;
	if (channels < 1)
		channels = 1;
	if (channels > MASTER_MIX_LOUDNESS_CHANNELS_MAX)
		channels = MASTER_MIX_LOUDNESS_CHANNELS_MAX;
	m->sample_rate = sample_rate;
	m->channels = channels;
	m->subblock_frames =
		(size_t)((uint64_t)sample_rate / 10u); /* 100 ms */
	if (m->subblock_frames == 0)
		m->subblock_frames = 1;
	init_biquads(m);
}

void master_mix_loudness_reset(struct master_mix_loudness_meter *m)
{
	if (!m)
		return;

	memset(m->hs_z1, 0, sizeof(m->hs_z1));
	memset(m->hs_z2, 0, sizeof(m->hs_z2));
	memset(m->hp_z1, 0, sizeof(m->hp_z1));
	memset(m->hp_z2, 0, sizeof(m->hp_z2));
	memset(m->ring, 0, sizeof(m->ring));
	memset(m->hist, 0, sizeof(m->hist));
	m->ring_pos = 0;
	m->ring_count = 0;
	m->sub_energy = 0.0;
	m->sub_frames = 0;
	m->hist_count = 0;
}

/* K-weighted sample for one channel, advancing its two biquads. */
static double k_weight(struct master_mix_loudness_meter *m, int c,
		       double x)
{
	/* High shelf. */
	double y = m->hs_b0 * x + m->hs_z1[c];
	m->hs_z1[c] = m->hs_b1 * x - m->hs_a1 * y + m->hs_z2[c];
	m->hs_z2[c] = m->hs_b2 * x - m->hs_a2 * y;

	/* High-pass. */
	const double z = m->hp_b0 * y + m->hp_z1[c];
	m->hp_z1[c] = m->hp_b1 * y - m->hp_a1 * z + m->hp_z2[c];
	m->hp_z2[c] = m->hp_b2 * y - m->hp_a2 * z;
	return z;
}

/* Mean-square of the window ending at the newest sub-block: up to @p max
 * entries from the ring plus the in-progress partial sub-block, which is
 * normalised by its own frame count so a short first block is not low. */
static double window_mean_square(const struct master_mix_loudness_meter *m,
				 size_t max)
{
	const bool partial = m->sub_frames > 0;
	const size_t completed = partial && m->ring_count >= max
					 ? max - 1
					 : (m->ring_count < max ? m->ring_count
								: max);
	double sum = 0.0;
	size_t used = 0;

	for (size_t i = 0; i < completed; i++) {
		/* Newest completed block is at ring_pos - 1. */
		const size_t idx =
			(m->ring_pos + MASTER_MIX_LOUDNESS_SHORT_BLOCKS - 1 -
			 i) %
			MASTER_MIX_LOUDNESS_SHORT_BLOCKS;
		sum += m->ring[idx];
		used++;
	}
	if (partial) {
		sum += m->sub_energy / (double)m->sub_frames;
		used++;
	}
	if (used == 0)
		return 0.0;
	return sum / (double)used;
}

static float lufs_from_mean_square(double ms)
{
	if (!(ms > 1e-12))
		return -120.0f;
	const double value = LUFS_OFFSET + 10.0 * log10(ms);
	if (!isfinite(value) || value < -120.0)
		return -120.0f;
	return (float)value;
}

/* 4x cubic (Catmull-Rom) interpolation between hist[1] and hist[2], using
 * hist[0] and the new sample as neighbours. Returns the largest interpolated
 * magnitude. */
static float inter_sample_peak(const float *p0, float p1, float p2, float p3)
{
	const double a = (double)p0[0];
	const double b = (double)p1;
	const double c = (double)p2;
	const double d = (double)p3;
	float best = 0.0f;

	for (int step = 1; step < 4; step++) {
		const double t = (double)step / 4.0;
		const double t2 = t * t;
		const double t3 = t2 * t;
		const double v =
			0.5 * ((2.0 * b) + (-a + c) * t +
			       (2.0 * a - 5.0 * b + 4.0 * c - d) * t2 +
			       (-a + 3.0 * b - 3.0 * c + d) * t3);
		const float mag = (float)fabs(v);
		if (mag > best)
			best = mag;
	}
	return best;
}

static void push_subblock(struct master_mix_loudness_meter *m)
{
	m->ring[m->ring_pos] = m->sub_energy / (double)m->sub_frames;
	m->ring_pos =
		(m->ring_pos + 1) % MASTER_MIX_LOUDNESS_SHORT_BLOCKS;
	if (m->ring_count < MASTER_MIX_LOUDNESS_SHORT_BLOCKS)
		m->ring_count++;
	m->sub_energy = 0.0;
	m->sub_frames = 0;
}

void master_mix_loudness_process(struct master_mix_loudness_meter *m,
				 const float *bus, int channels, size_t frames,
				 struct master_mix_loudness_result *out)
{
	if (!out)
		return;

	memset(out, 0, sizeof(*out));
	if (!m)
		return;

	int ch = channels;
	if (ch < 0)
		ch = 0;
	if (ch > MASTER_MIX_LOUDNESS_CHANNELS_MAX)
		ch = MASTER_MIX_LOUDNESS_CHANNELS_MAX;
	if (m->channels > 0 && ch > m->channels)
		ch = m->channels;

	if (frames == 0 || ch == 0 || !bus) {
		out->momentary_lufs = lufs_from_mean_square(
			window_mean_square(m, MASTER_MIX_LOUDNESS_MOMENTARY_BLOCKS));
		out->short_lufs = lufs_from_mean_square(
			window_mean_square(m, MASTER_MIX_LOUDNESS_SHORT_BLOCKS));
		return;
	}

	double sum_sq = 0.0;
	float peak = 0.0f;
	float true_peak = 0.0f;

	/* Sample peak, RMS and the interpolated true peak per channel. The
	 * interpolation evaluates the segment between hist[1] and hist[2]
	 * once hist[0] and the new sample bound it. */
	const size_t prior = m->hist_count;
	for (int c = 0; c < ch; c++) {
		const float *p = bus + (size_t)c * frames;
		for (size_t f = 0; f < frames; f++) {
			const float x = p[f];
			const float mag = fabsf(x);
			if (mag > peak)
				peak = mag;
			if (mag > true_peak)
				true_peak = mag;
			if (prior + f >= 3) {
				const float ip = inter_sample_peak(
					&m->hist[c][0], m->hist[c][1],
					m->hist[c][2], x);
				if (ip > true_peak)
					true_peak = ip;
			}
			m->hist[c][0] = m->hist[c][1];
			m->hist[c][1] = m->hist[c][2];
			m->hist[c][2] = x;
			sum_sq += (double)x * (double)x;
		}
	}
	m->hist_count += frames;
	if (m->hist_count > 3)
		m->hist_count = 3;

	out->peak = peak;
	out->true_peak = true_peak;
	out->rms = (float)sqrt(sum_sq / ((double)ch * (double)frames));

	/* K-weighted loudness with 100 ms sub-blocks: one sub-block spans
	 * all channels, so the frame loop is the outer one. */
	for (size_t f = 0; f < frames; f++) {
		for (int c = 0; c < ch; c++) {
			const double y = k_weight(
				m, c, (double)bus[(size_t)c * frames + f]);
			m->sub_energy += y * y;
		}
		m->sub_frames++;
		if (m->sub_frames >= m->subblock_frames)
			push_subblock(m);
	}

	out->momentary_lufs = lufs_from_mean_square(
		window_mean_square(m, MASTER_MIX_LOUDNESS_MOMENTARY_BLOCKS));
	out->short_lufs = lufs_from_mean_square(
		window_mean_square(m, MASTER_MIX_LOUDNESS_SHORT_BLOCKS));
}

unsigned master_mix_loudness_warning(float short_lufs, float true_peak)
{
	unsigned flags = 0;
	if (short_lufs > -100.0f && short_lufs > MASTER_MIX_LOUDNESS_WARN_LUFS)
		flags |= MASTER_MIX_LOUDNESS_WARN_LUFS_FLAG;
	if (true_peak >
	    master_mix_loudness_db_to_linear(
		    MASTER_MIX_LOUDNESS_WARN_TRUE_PEAK_DB))
		flags |= MASTER_MIX_LOUDNESS_WARN_TRUE_PEAK_FLAG;
	return flags;
}

float master_mix_loudness_linear_to_db(float linear)
{
	if (!(linear > 0.0f))
		return -120.0f;
	const float db = 20.0f * log10f(linear);
	if (!isfinite(db) || db < -120.0f)
		return -120.0f;
	return db;
}

float master_mix_loudness_db_to_linear(float db)
{
	if (!(db > -120.0f))
		return 0.0f;
	if (db > 200.0f)
		db = 200.0f;
	return powf(10.0f, db / 20.0f);
}
