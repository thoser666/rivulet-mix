/*
 * Master Audio Mix plugin for OBS Studio - encoder (stream) mix guard
 *
 * Pure helpers for the measurement-only stream mix path: selection masks,
 * the OBS track routing parser and the unclamped sum of the selected track
 * mixes. Kept free of OBS dependencies so they can be unit-tested standalone.
 *
 * Copyright (C) 2026 Steffen Brumm
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MASTER_MIX_STREAM_TRACKS 6
#define MASTER_MIX_STREAM_MASK_ALL ((1u << MASTER_MIX_STREAM_TRACKS) - 1u)

/** Which OBS output tracks the encoder receives. */
struct master_mix_stream_routing {
	/** Tracks mixed into the stream output (bit 0 = track 1). */
	unsigned stream_mask;
	/** Tracks mixed into the recording output (bit 0 = track 1). */
	unsigned record_mask;
	/** True when both masks were read from OBS' profile config. */
	bool from_obs;
};

/** Drops bits outside the six OBS tracks. An empty mask (0) is valid and
 *  measures silence. */
unsigned master_mix_stream_mask(unsigned mask);

/** Parses OBS' profile keys into the stream and record track masks.
 *
 *  @p mode is the [Output] Mode value ("Simple" or "Advanced").
 *  @p adv_track_index is [AdvOut] TrackIndex (1..6, the one streamed track).
 *  @p adv_rec_tracks is [AdvOut] RecTracks (bit mask of recorded tracks).
 *  @p simple_rec_tracks is [SimpleOutput] RecTracks (bit mask); when it is
 *  missing, simple mode records track 1, as OBS does.
 *
 *  Returns false when the routing cannot be read completely; @p out is then
 *  zeroed with from_obs = false, so the caller can fall back to measuring all
 *  six tracks. In simple mode OBS always streams track 1. */
bool master_mix_stream_parse_obs(const char *mode,
				 const char *adv_track_index,
				 const char *adv_rec_tracks,
				 const char *simple_rec_tracks,
				 struct master_mix_stream_routing *out);

/** Sums exactly the selected track mixes into @p out (planar float, one
 *  plane per channel, @p frames samples). The sum is not clamped, so peaks
 *  above 0 dBFS stay visible. Tracks with a NULL buffer, bits outside the
 *  six OBS tracks and indices at or beyond @p track_count are skipped; an
 *  empty selection or missing tracks produce silence.
 *
 *  @p out and @p peak_out may be NULL. On return @p peak_out (when given)
 *  holds the largest absolute sample of the sum, or 0 for silence. */
void master_mix_stream_sum_selected(float *out, float *const *tracks,
				    int track_count, unsigned mask, int channels,
				    size_t frames, float *peak_out);

#ifdef __cplusplus
}
#endif
