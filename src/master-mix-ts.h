/*
 * Timestamp arithmetic for feeding the master bus into OBS
 *
 * Copyright (C) 2026 Steffen Brumm
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program. If not, see <https://www.gnu.org/licenses/>
 */

#pragma once

#include <stdint.h>

/*
 * Why this file exists
 * ====================
 *
 * The raw mix callback (obs_add_raw_audio_callback) hands us the block that
 * has just finished mixing, and its data->timestamp is the *exact* start of
 * the audio cycle that block belongs to: audio_callback() sets *out_ts to
 * ts.start (libobs/obs-audio.c) and libobs/media-io/audio-io.c passes that
 * value straight through to do_audio_output(). We register with the mix
 * format/rate, so no resampler runs and nothing shifts the timestamp.
 *
 * OBS can only render the block in the *next* cycle, so the timestamp we
 * hand to obs_source_output_audio() has to name the start of that cycle.
 * Predicting it is subtle, because libobs uses three different clocks:
 *
 *   1. The audio thread's cycle clock:
 *        audio_time = start_time + audio_frames_to_ns(rate, samples)
 *      with samples growing by AUDIO_OUTPUT_FRAMES per cycle
 *      (libobs/media-io/audio-io.c). audio_frames_to_ns() truncates, so the
 *      *cycle length* alternates between floor() and floor()+1 ns
 *      (21333333/21333334 ns at 48 kHz, 10666666/10666667 ns at 96 kHz).
 *      There is no exact fixed block length to add.
 *
 *   2. source->audio_ts, which discard_audio() pins to ts.end, i.e. to the
 *      exact cycle clock above.
 *
 *   3. next_audio_ts_min, which obs_source_output_audio() uses to *smooth*
 *      whatever timestamp we pass (libobs/obs-source.c): each block advances
 *      it by conv_frames_to_time(rate, frames), which truncates the same way.
 *      So from the second block onwards our own timestamp is discarded and
 *      only the first one seeds this series - and this series drifts away
 *      from the cycle clock by a fraction of a nanosecond per block.
 *
 * Consequences we have to design around:
 *
 *   - If the smoothed timestamp ever drops below source->audio_ts,
 *     obs-source.c calls reset_audio_data(), which drags audio_ts onto the
 *     drifting series. audio_ts then permanently lags the cycle clock, so
 *     every cycle audio_callback() sees min_ts < ts.start and calls
 *     add_audio_buffering() with a sub-frame offset. That logs
 *     "adding 0 milliseconds of audio buffering (source: Master)" once per
 *     block, and once the accumulated lag passes one frame OBS really grows
 *     its buffering ("adding 21 ms ..." at 48 kHz).
 *   - add_audio_buffering() is additionally not safe to enter with such a
 *     small offset: in OBS 31.1.1 (libobs/obs-audio.c) `struct ts_info
 *     new_ts;` is left uninitialised and new_ts.end is only assigned inside
 *     `while (ticks--)`, so a ticks == 0 call publishes a garbage ts.end into
 *     the ts_info that mix_audio() and discard_audio() then hand to *every*
 *     audio source in the process.
 *
 * The fix is a constant lead. It keeps our timestamp comfortably ahead of
 * audio_ts for the whole smoothing series, so audio_ts stays on the exact
 * cycle clock, min_ts == ts.start, and add_audio_buffering() is never
 * entered at all. The lead has to stay below TS_SMOOTHING_THRESHOLD (70 ms,
 * libobs/obs-source.c): past that OBS stops taking the push_back path and
 * starts placing the block far into the future, which grows the input
 * buffer instead. It only costs latency on the monitoring path; the direct
 * device output does not use it.
 *
 * The same threshold is hit a second time, by a different difference: the
 * smoothing branch is only taken while our submitted timestamp stays within
 * 70 ms of next_audio_ts_min, and that difference is one block, not
 * lead + block. A block exceeds 70 ms only below ~14.6 kHz, so this holds
 * for every rate OBS can be configured with.
 */

/** Fixed lead applied to every block handed to the private OBS source. */
#define MASTER_MIX_SOURCE_LEAD_NS 40000000ULL /* 40 ms */

/** Upper bound the lead must respect, mirroring TS_SMOOTHING_THRESHOLD in
 *  libobs/obs-source.c. Kept here so the unit tests can assert it. */
#define MASTER_MIX_TS_MAX_LEAD_NS 70000000ULL /* 70 ms */

/**
 * Identical arithmetic to libobs' audio_frames_to_ns(): truncating integer
 * division, i.e. frames * 1e9 / sample_rate with the remainder dropped.
 */
static inline uint64_t master_mix_ts_frames_to_ns(uint64_t frames,
						  uint32_t sample_rate)
{
	if (!sample_rate)
		return 0;
	return (frames * UINT64_C(1000000000)) / sample_rate;
}

/**
 * Timestamp for a bus block that was mixed during the cycle starting at
 * cycle_start_ns: one block later (the cycle that can render it) plus
 * MASTER_MIX_SOURCE_LEAD_NS.
 */
static inline uint64_t master_mix_ts_source_timestamp(uint64_t cycle_start_ns,
						      uint64_t frames,
						      uint32_t sample_rate)
{
	return cycle_start_ns +
	       master_mix_ts_frames_to_ns(frames, sample_rate) +
	       MASTER_MIX_SOURCE_LEAD_NS;
}