/*
 * Master Audio Mix plugin for OBS Studio - encoder (stream) mix guard
 *
 * Pure helpers for the measurement-only stream mix path. No OBS types.
 *
 * Copyright (C) 2026 Steffen Brumm
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "master-mix-stream.h"

static bool ascii_ieq(const char *a, const char *b)
{
	if (!a || !b)
		return false;
	while (*a && *b) {
		if (tolower((unsigned char)*a) != tolower((unsigned char)*b))
			return false;
		a++;
		b++;
	}
	return *a == '\0' && *b == '\0';
}

static bool parse_uint(const char *text, unsigned *out)
{
	if (!text)
		return false;
	while (*text && isspace((unsigned char)*text))
		text++;
	if (!*text)
		return false;
	char *end = NULL;
	const long value = strtol(text, &end, 10);
	if (end == text || value < 0 || value > 0x7fffffffL)
		return false;
	while (*end && isspace((unsigned char)*end))
		end++;
	if (*end != '\0')
		return false;
	*out = (unsigned)value;
	return true;
}

unsigned master_mix_stream_mask(unsigned mask)
{
	return mask & MASTER_MIX_STREAM_MASK_ALL;
}

bool master_mix_stream_parse_obs(const char *mode,
				 const char *adv_track_index,
				 const char *adv_rec_tracks,
				 const char *simple_rec_tracks,
				 struct master_mix_stream_routing *out)
{
	if (!out)
		return false;
	memset(out, 0, sizeof(*out));

	if (!mode)
		return false;

	if (ascii_ieq(mode, "Simple")) {
		out->stream_mask = 1u;
		/* Simple mode records one selected track; older profiles do
		 * not carry RecTracks and record track 1. */
		if (!simple_rec_tracks || !*simple_rec_tracks) {
			out->record_mask = 1u;
		} else {
			unsigned rec = 0;
			if (!parse_uint(simple_rec_tracks, &rec))
				return false;
			out->record_mask = master_mix_stream_mask(rec);
		}
		out->from_obs = true;
		return true;
	}

	if (ascii_ieq(mode, "Advanced")) {
		unsigned index = 0;
		unsigned rec = 0;
		if (!parse_uint(adv_track_index, &index) || index < 1 ||
		    index > MASTER_MIX_STREAM_TRACKS)
			return false;
		if (!parse_uint(adv_rec_tracks, &rec))
			return false;
		out->stream_mask = 1u << (index - 1);
		out->record_mask = master_mix_stream_mask(rec);
		out->from_obs = true;
		return true;
	}

	return false;
}

void master_mix_stream_sum_selected(float *out, float *const *tracks,
				    int track_count, unsigned mask, int channels,
				    size_t frames, float *peak_out)
{
	if (peak_out)
		*peak_out = 0.0f;
	if (!out)
		return;
	const size_t samples = channels > 0 ? (size_t)channels * frames : 0;
	if (samples > 0)
		memset(out, 0, samples * sizeof(float));
	if (!tracks || channels <= 0 || frames == 0)
		return;

	const unsigned selected = master_mix_stream_mask(mask);
	for (int t = 0; t < track_count && t < MASTER_MIX_STREAM_TRACKS; t++) {
		if (!(selected & (1u << t)))
			continue;
		const float *src = tracks[t];
		if (!src)
			continue;
		for (size_t i = 0; i < samples; i++)
			out[i] += src[i];
	}

	float peak = 0.0f;
	for (size_t i = 0; i < samples; i++) {
		const float mag = fabsf(out[i]);
		if (mag > peak)
			peak = mag;
	}
	if (peak_out)
		*peak_out = peak;
}
