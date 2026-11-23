/*
 * Master Audio Mix plugin for OBS Studio - DSP core
 *
 * Pure signal-processing helpers, kept free of OBS dependencies so they
 * can be unit-tested standalone.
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

/** Copies one audio block from planar source planes into a planar
 *  destination buffer (dst[c * frames + f]) and returns the peak
 *  magnitude across all channels. Missing planes (NULL) are treated as
 *  silence. */
float master_mix_dsp_capture(float *dst, const float *const *src,
			     int channels, size_t frames);

/** Sums n_mixes planar buffers (each channels x frames) into the planar
 *  bus, applies a linear gain, clamps the result to [-1, 1] and reports
 *  the pre-gain ("real mix") and post-gain peaks. */
void master_mix_dsp_finalise(float *bus, const float *const *mixes,
			     size_t n_mixes, int channels, size_t frames,
			     float gain, float *pre_peak, float *post_peak);

/** Peak-hold with exponential decay (~4 dB/s at 30 Hz UI refresh):
 *  rises instantly to a new peak, otherwise decays 1 % per call. */
float master_mix_dsp_peak_hold(float post_peak, float peak_hold);

#ifdef __cplusplus
}
#endif
