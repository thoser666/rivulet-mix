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

#include <math.h>
#include <string.h>

#include "master-mix-dsp.h"

float master_mix_dsp_capture(float *dst, const float *const *src,
			     int channels, size_t frames)
{
	float peak = 0.0f;
	for (int c = 0; c < channels; c++) {
		const float *s = src ? src[c] : NULL;
		float *d = dst + (size_t)c * frames;
		if (!s) {
			memset(d, 0, frames * sizeof(float));
			continue;
		}
		for (size_t f = 0; f < frames; f++) {
			const float v = s[f];
			const float a = fabsf(v);
			if (a > peak)
				peak = a;
			d[f] = v;
		}
	}
	return peak;
}

void master_mix_dsp_finalise(float *bus, const float *const *mixes,
			     size_t n_mixes, int channels, size_t frames,
			     float gain, float *pre_peak, float *post_peak)
{
	float pre = 0.0f;
	float post = 0.0f;

	if (n_mixes == 0 || mixes == NULL) {
		memset(bus, 0, (size_t)channels * frames * sizeof(float));
		*pre_peak = pre;
		*post_peak = post;
		return;
	}

	for (int c = 0; c < channels; c++) {
		float *out = bus + (size_t)c * frames;

		/* Start with the first mix, then add the remaining ones. */
		memcpy(out, mixes[0] + (size_t)c * frames,
		       frames * sizeof(float));
		for (size_t m = 1; m < n_mixes; m++) {
			const float *src = mixes[m] + (size_t)c * frames;
			for (size_t f = 0; f < frames; f++)
				out[f] += src[f];
		}

		/* Pre-fader peak, master gain, clamp for the monitored bus. */
		for (size_t f = 0; f < frames; f++) {
			const float a = fabsf(out[f]);
			if (a > pre)
				pre = a;

			float v = out[f] * gain;
			if (v > 1.0f)
				v = 1.0f;
			else if (v < -1.0f)
				v = -1.0f;
			out[f] = v;

			if (fabsf(v) > post)
				post = fabsf(v);
		}
	}

	*pre_peak = pre;
	*post_peak = post;
}

float master_mix_dsp_peak_hold(float post_peak, float peak_hold)
{
	if (post_peak >= peak_hold)
		return post_peak;
	return peak_hold * 0.99f;
}
