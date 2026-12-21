/*
 * Master Audio Mix plugin for OBS Studio - loudness and peak measurement
 *
 * Pure measurement helpers, kept free of OBS dependencies so they can be
 * unit-tested standalone. The loudness figures follow the ITU-R BS.1770 /
 * EBU R128 K-weighting and window lengths; the true-peak value is a 4x
 * inter-sample estimate, not a certified meter.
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

/** Short-term loudness above this value raises the streaming warning:
 *  -14 LUFS is the usual loudness target of the large streaming services. */
#define MASTER_MIX_LOUDNESS_WARN_LUFS (-14.0f)

/** True-peak estimate above this value raises the streaming warning. */
#define MASTER_MIX_LOUDNESS_WARN_TRUE_PEAK_DB (-1.0f)

#define MASTER_MIX_LOUDNESS_WARN_LUFS_FLAG 1u
#define MASTER_MIX_LOUDNESS_WARN_TRUE_PEAK_FLAG 2u

#define MASTER_MIX_LOUDNESS_CHANNELS_MAX 8

/** Number of 100 ms sub-blocks in the short-term (3 s) window. */
#define MASTER_MIX_LOUDNESS_SHORT_BLOCKS 30
/** Number of 100 ms sub-blocks in the momentary (400 ms) window. */
#define MASTER_MIX_LOUDNESS_MOMENTARY_BLOCKS 4

/** One measurement result for the block that was just processed. */
struct master_mix_loudness_result {
	/** RMS across all channels and frames of the block (linear). */
	float rms;
	/** Largest absolute sample in the block. */
	float peak;
	/** Inter-sample peak estimate (4x cubic interpolation). */
	float true_peak;
	/** K-weighted loudness over the last ~400 ms in LUFS. */
	float momentary_lufs;
	/** K-weighted loudness over the last up to 3 s in LUFS. */
	float short_lufs;
};

/** Measurement state. Owned by the audio thread. */
struct master_mix_loudness_meter {
	unsigned sample_rate;
	int channels;

	/* K-weighting: high-shelf followed by a high-pass, transposed direct
	 * form II per channel, double precision. */
	double hs_b0, hs_b1, hs_b2, hs_a1, hs_a2;
	double hp_b0, hp_b1, hp_b2, hp_a1, hp_a2;
	double hs_z1[MASTER_MIX_LOUDNESS_CHANNELS_MAX];
	double hs_z2[MASTER_MIX_LOUDNESS_CHANNELS_MAX];
	double hp_z1[MASTER_MIX_LOUDNESS_CHANNELS_MAX];
	double hp_z2[MASTER_MIX_LOUDNESS_CHANNELS_MAX];

	/* Current 100 ms sub-block: sum of K-weighted squared samples over
	 * all channels, and how many frames it already holds. */
	double sub_energy;
	size_t sub_frames;
	size_t subblock_frames;

	/* Ring of completed sub-blocks, normalised to mean-square per frame,
	 * so a partial first or last block is not weighted low. */
	double ring[MASTER_MIX_LOUDNESS_SHORT_BLOCKS];
	size_t ring_pos;
	size_t ring_count;

	/* True-peak interpolation history per channel: the three previous
	 * samples, so a segment can be evaluated once its right neighbour is
	 * known. */
	float hist[MASTER_MIX_LOUDNESS_CHANNELS_MAX][3];
	size_t hist_count;
};

/** Prepares a meter. A zero or absurd sample rate falls back to 48000 Hz;
 *  channels outside 1..MASTER_MIX_LOUDNESS_CHANNELS_MAX are clamped. */
void master_mix_loudness_init(struct master_mix_loudness_meter *m,
			      unsigned sample_rate, int channels);

/** Clears all filter and window state. Keeps sample rate and channels. */
void master_mix_loudness_reset(struct master_mix_loudness_meter *m);

/** Measures one planar float block (channel c at bus[c * frames + f]).
 *  @p out is zeroed for frames == 0, except the loudness windows which
 *  still report the accumulated state. */
void master_mix_loudness_process(struct master_mix_loudness_meter *m,
				 const float *bus, int channels, size_t frames,
				 struct master_mix_loudness_result *out);

/** Bit mask of MASTER_MIX_LOUDNESS_WARN_* flags for the given values.
 *  A silent or unmeasured short_lufs (<= -100) never raises the LUFS
 *  flag; the true-peak flag compares against -1 dBTP. */
unsigned master_mix_loudness_warning(float short_lufs, float true_peak);

/** Linear amplitude to dBFS, with -120 as the finite silence sentinel. */
float master_mix_loudness_linear_to_db(float linear);

/** dB to linear amplitude. Values at or below -120 return 0; absurd
 *  inputs are clamped so a hand-edited profile cannot produce an
 *  infinity or a non-finite value. */
float master_mix_loudness_db_to_linear(float db);

#ifdef __cplusplus
}
#endif
