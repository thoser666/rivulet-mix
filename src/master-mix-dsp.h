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
 *  bus and applies a linear gain. Reports the pre-gain ("real mix") and
 *  the pre-clamp post-gain peaks. The bus is deliberately left unclamped:
 *  the limiter has to see the real peaks to act on them. Clamp with
 *  master_mix_dsp_clamp() before handing the bus out. */
void master_mix_dsp_sum(float *bus, const float *const *mixes,
			size_t n_mixes, int channels, size_t frames,
			float gain, float *pre_peak, float *post_peak);

/** Clamps every sample of a planar bus to [-1, 1] in place. */
void master_mix_dsp_clamp(float *bus, int channels, size_t frames);

/** Multiplies every sample of a planar bus by @p gain in place. This is the
 *  monitor volume: it scales what is played back without touching the values
 *  the master meter reports, so it must run after the levels were taken. */
void master_mix_dsp_apply_gain(float *bus, int channels, size_t frames,
			       float gain);

/** Maps the dock's 0-100 % monitor volume to the linear gain of the
 *  playback stage. Anything outside that range is clamped, so neither a
 *  slider nor a hand-edited profile can ask for a boost above the
 *  mastered bus (it would sit behind the limiter and clip again). */
float master_mix_dsp_monitor_gain_from_percent(int percent);

/** Peak magnitude of a planar bus. 0 for no channels, no frames or no
 *  buffer. */
float master_mix_dsp_peak(const float *bus, int channels, size_t frames);

/* Gain ramp (de-zippering)
 *
 * A per-stage gain moves from its current value to the new target in a short
 * linear ramp instead of jumping in one sample. Used for the master fader and
 * mute, the monitor volume and every track fader and mute. The ramp state is
 * owned by the audio thread, like the limiter envelope.
 */

/** Ramp length in milliseconds for every gain change. */
#define MASTER_MIX_RAMP_MS 10.0f

/** Largest gain a ramp accepts (the master and track fader maximum). */
#define MASTER_MIX_RAMP_GAIN_MAX 1.5f

struct master_mix_ramp {
	/** Gain currently applied to the bus. */
	float current;
	/** Gain the ramp is heading to. */
	float target;
	/** Gain change per sample while remaining > 0. */
	float step;
	/** Samples left in the current ramp; 0 means idle at target. */
	unsigned remaining;
	/** Length of one full ramp in samples, derived from the sample rate. */
	unsigned ramp_samples;
};

/** Prepares a ramp that starts at @p initial (no fade-in on the first block).
 *  A NaN or out-of-range initial value is sanitised like a target. */
void master_mix_ramp_init(struct master_mix_ramp *ramp, unsigned sample_rate,
			  float initial);

/** Snaps the ramp to @p gain immediately (start of a block after a profile
 *  load, so a restored state does not fade in). */
void master_mix_ramp_reset(struct master_mix_ramp *ramp, float gain);

/** Sets a new target. An unchanged target is ignored; a changed target
 *  starts a full ramp from the current gain, so a move during a running ramp
 *  continues without a jump. NaN and negative targets become 0, values above
 *  MASTER_MIX_RAMP_GAIN_MAX are clamped. */
void master_mix_ramp_set_target(struct master_mix_ramp *ramp, float target);

/** Returns 1 while the ramp is still moving, 0 when it sits at its target. */
int master_mix_ramp_active(const struct master_mix_ramp *ramp);

/** Scales a planar bus in place by the ramped gain and returns its peak
 *  magnitude. When the ramp is idle at unity the bus is left untouched. */
float master_mix_ramp_apply(struct master_mix_ramp *ramp, float *bus,
			    int channels, size_t frames);

/** Sums n_mixes planar buffers into the planar bus, applies a linear gain,
 *  clamps the result to [-1, 1] and reports the pre-gain (the "real mix",
 *  unclamped) and post-gain peaks. This is the no-limiter path. */
void master_mix_dsp_finalise(float *bus, const float *const *mixes,
			     size_t n_mixes, int channels, size_t frames,
			     float gain, float *pre_peak, float *post_peak);

/** Peak-hold with exponential decay (~4 dB/s at 30 Hz UI refresh):
 *  rises instantly to a new peak, otherwise decays 1 % per call. */
float master_mix_dsp_peak_hold(float post_peak, float peak_hold);

/* Master limiter
 *
 * A sample-peak limiter for the master bus. The mix can exceed 0 dBFS (six
 * tracks summed, plus the fader), and a hard clamp turns that into broadband
 * distortion. This stage instead keeps the bus at a threshold below full
 * scale with a gain envelope:
 *
 *  - attack is instantaneous (per sample), so no sample leaves the stage
 *    above the threshold - there is no look-ahead, and therefore no added
 *    latency and no pre-ringing;
 *  - release is a one-pole exponential toward unity, so the gain comes back
 *    smoothly instead of pumping between blocks;
 *  - one gain is shared by all channels, which preserves the stereo image;
 *  - the result is still clamped afterwards as a safety net.
 *
 * The gain envelope lives in this struct; it is owned by the audio thread and
 * must be reset before the stage is switched on (master_mix_limiter_reset()).
 */

/** Default threshold: -1 dBFS, leaving a little headroom for the encoders. */
#define MASTER_MIX_LIMITER_THRESHOLD 0.891251f

/** Default release time in milliseconds (how fast the gain recovers). */
#define MASTER_MIX_LIMITER_RELEASE_MS 100.0f

struct master_mix_limiter {
	/** Linear threshold (0..1) the bus is held below. */
	float threshold;
	/** One-pole release coefficient per sample, derived from the time. */
	float release;
	/** Current gain, 1.0 = no reduction. Audio-thread state. */
	float gain;
};

/** Prepares a limiter. Out-of-range arguments fall back to the defaults
 *  above, so a bad settings file cannot make the stage a no-op or a
 *  sample-wide mute. */
void master_mix_limiter_init(struct master_mix_limiter *limiter,
			     float threshold, float release_ms,
			     unsigned sample_rate);

/** Sets the gain envelope back to unity (no reduction). */
void master_mix_limiter_reset(struct master_mix_limiter *limiter);

/** Limits @p bus in place. Returns the strongest gain reduction applied in
 *  this block in dB (>= 0, 0 when the limiter did not act). */
float master_mix_limiter_process(struct master_mix_limiter *limiter,
				 float *bus, int channels, size_t frames);

#ifdef __cplusplus
}
#endif
