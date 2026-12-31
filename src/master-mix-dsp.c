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

void master_mix_dsp_sum(float *bus, const float *const *mixes,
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

		/* Pre-fader peak, then the master gain. No clamp here: a
		 * following limiter needs the real peaks. */
		for (size_t f = 0; f < frames; f++) {
			const float a = fabsf(out[f]);
			if (a > pre)
				pre = a;

			const float v = out[f] * gain;
			out[f] = v;
			if (fabsf(v) > post)
				post = fabsf(v);
		}
	}

	*pre_peak = pre;
	*post_peak = post;
}

void master_mix_dsp_clamp(float *bus, int channels, size_t frames)
{
	if (!bus)
		return;

	for (int c = 0; c < channels; c++) {
		float *p = bus + (size_t)c * frames;
		for (size_t f = 0; f < frames; f++) {
			if (p[f] > 1.0f)
				p[f] = 1.0f;
			else if (p[f] < -1.0f)
				p[f] = -1.0f;
		}
	}
}

void master_mix_dsp_apply_gain(float *bus, int channels, size_t frames,
			       float gain)
{
	/* Unity is the default and drags happen at 30 Hz, so skip the loop
	 * instead of multiplying the bus by exactly 1.0. */
	if (!bus || channels <= 0 || frames == 0 || gain == 1.0f)
		return;

	const size_t samples = (size_t)channels * frames;
	for (size_t i = 0; i < samples; i++)
		bus[i] *= gain;
}

float master_mix_dsp_monitor_gain_from_percent(int percent)
{
	if (percent < 0)
		percent = 0;
	else if (percent > 100)
		percent = 100;
	return (float)percent / 100.0f;
}

float master_mix_dsp_peak(const float *bus, int channels, size_t frames)
{
	float peak = 0.0f;
	if (!bus)
		return peak;

	for (int c = 0; c < channels; c++) {
		const float *p = bus + (size_t)c * frames;
		for (size_t f = 0; f < frames; f++) {
			const float a = fabsf(p[f]);
			if (a > peak)
				peak = a;
		}
	}
	return peak;
}

static float ramp_sanitise(float gain)
{
	/* Written so NaN falls through to 0, like master_mix_track_gain_clamp. */
	if (!(gain > 0.0f))
		return 0.0f;
	if (gain > MASTER_MIX_RAMP_GAIN_MAX)
		return MASTER_MIX_RAMP_GAIN_MAX;
	return gain;
}

void master_mix_ramp_init(struct master_mix_ramp *ramp, unsigned sample_rate,
			  float initial)
{
	if (!ramp)
		return;
	if (sample_rate == 0)
		sample_rate = 48000;
	unsigned samples = (unsigned)((double)sample_rate *
				      MASTER_MIX_RAMP_MS / 1000.0 + 0.5);
	if (samples == 0)
		samples = 1;
	ramp->ramp_samples = samples;
	ramp->current = ramp_sanitise(initial);
	ramp->target = ramp->current;
	ramp->step = 0.0f;
	ramp->remaining = 0;
}

void master_mix_ramp_reset(struct master_mix_ramp *ramp, float gain)
{
	if (!ramp)
		return;
	ramp->current = ramp_sanitise(gain);
	ramp->target = ramp->current;
	ramp->step = 0.0f;
	ramp->remaining = 0;
}

void master_mix_ramp_set_target(struct master_mix_ramp *ramp, float target)
{
	if (!ramp)
		return;
	target = ramp_sanitise(target);
	if (target == ramp->target && ramp->remaining == 0)
		return;
	if (target == ramp->target)
		return;
	ramp->target = target;
	if (ramp->ramp_samples == 0 || ramp->current == target) {
		ramp->current = target;
		ramp->step = 0.0f;
		ramp->remaining = 0;
		return;
	}
	ramp->remaining = ramp->ramp_samples;
	ramp->step = (target - ramp->current) / (float)ramp->ramp_samples;
}

int master_mix_ramp_active(const struct master_mix_ramp *ramp)
{
	return ramp && ramp->remaining > 0;
}

float master_mix_ramp_apply(struct master_mix_ramp *ramp, float *bus,
			    int channels, size_t frames)
{
	if (!ramp || !bus || channels <= 0 || frames == 0)
		return 0.0f;

	if (ramp->remaining == 0 && ramp->current == 1.0f)
		return master_mix_dsp_peak(bus, channels, frames);

	float peak = 0.0f;
	for (size_t f = 0; f < frames; f++) {
		if (ramp->remaining > 0) {
			ramp->current += ramp->step;
			ramp->remaining--;
			if (ramp->remaining == 0)
				ramp->current = ramp->target;
		}
		const float g = ramp->current;
		for (int c = 0; c < channels; c++) {
			float *p = &bus[(size_t)c * frames + f];
			const float v = *p * g;
			*p = v;
			const float a = fabsf(v);
			if (a > peak)
				peak = a;
		}
	}
	return peak;
}

void master_mix_dsp_finalise(float *bus, const float *const *mixes,
			     size_t n_mixes, int channels, size_t frames,
			     float gain, float *pre_peak, float *post_peak)
{
	master_mix_dsp_sum(bus, mixes, n_mixes, channels, frames, gain,
			   pre_peak, post_peak);
	master_mix_dsp_clamp(bus, channels, frames);

	/* The clamped bus cannot exceed full scale, so the reported post-gain
	 * peak is the raw one capped at 1.0. */
	if (*post_peak > 1.0f)
		*post_peak = 1.0f;
}

float master_mix_dsp_peak_hold(float post_peak, float peak_hold)
{
	if (post_peak >= peak_hold)
		return post_peak;
	return peak_hold * 0.99f;
}

void master_mix_limiter_init(struct master_mix_limiter *limiter,
			     float threshold, float release_ms,
			     unsigned sample_rate)
{
	if (!limiter)
		return;

	if (!(threshold > 0.0f) || threshold > 1.0f)
		threshold = MASTER_MIX_LIMITER_THRESHOLD;
	if (!(release_ms > 0.0f))
		release_ms = MASTER_MIX_LIMITER_RELEASE_MS;
	if (sample_rate == 0)
		sample_rate = 48000;

	limiter->threshold = threshold;
	/* One-pole release: the time constant is the release time, so the
	 * gain is back within ~1 % after five of them. */
	const float tau = release_ms * 0.001f * (float)sample_rate;
	limiter->release = 1.0f - expf(-1.0f / tau);
	limiter->gain = 1.0f;
}

void master_mix_limiter_reset(struct master_mix_limiter *limiter)
{
	if (limiter)
		limiter->gain = 1.0f;
}

float master_mix_limiter_process(struct master_mix_limiter *limiter,
				 float *bus, int channels, size_t frames)
{
	if (!limiter || !bus || channels <= 0 || frames == 0)
		return 0.0f;

	/* Keep the envelope inside (0, 1]: a hand-edited or uninitialised
	 * struct must not silence the bus. */
	if (!(limiter->threshold > 0.0f) || limiter->threshold > 1.0f)
		limiter->threshold = MASTER_MIX_LIMITER_THRESHOLD;
	if (!(limiter->release > 0.0f) || limiter->release > 1.0f)
		limiter->release = 0.001f;
	if (!(limiter->gain > 0.0f) || limiter->gain > 1.0f)
		limiter->gain = 1.0f;

	float min_gain = 1.0f;

	/* Frame by frame, because one gain has to serve every channel of the
	 * same instant - otherwise the stereo image would shift. */
	for (size_t f = 0; f < frames; f++) {
		float peak = 0.0f;
		for (int c = 0; c < channels; c++) {
			const float a =
				fabsf(bus[(size_t)c * frames + f]);
			if (a > peak)
				peak = a;
		}

		float target = 1.0f;
		if (peak > limiter->threshold)
			target = limiter->threshold / peak;

		if (target < limiter->gain)
			limiter->gain = target; /* instant attack */
		else
			limiter->gain +=
				(1.0f - limiter->gain) * limiter->release;

		if (limiter->gain < min_gain)
			min_gain = limiter->gain;

		for (int c = 0; c < channels; c++) {
			float *p = &bus[(size_t)c * frames + f];
			float v = *p * limiter->gain;
			/* Safety net: rounding and an in-flight gain
			 * increase can leave a sample a hair above 1.0. */
			if (v > 1.0f)
				v = 1.0f;
			else if (v < -1.0f)
				v = -1.0f;
			*p = v;
		}
	}

	if (min_gain >= 1.0f)
		return 0.0f;
	return -20.0f * log10f(min_gain);
}
