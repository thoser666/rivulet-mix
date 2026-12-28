/*
 * Master Audio Mix plugin for OBS Studio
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
 * with this program. If not, see <https://www.gnu.org/licenses/>.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Sample formats the WAV writer supports. Values are persisted as
 *  record_format, so do not renumber them. */
enum master_mix_wav_format {
	MASTER_MIX_WAV_FLOAT32 = 0,
	MASTER_MIX_WAV_PCM24 = 1,
	MASTER_MIX_WAV_PCM16 = 2,
};

/** Result of opening (and exclusively creating) a WAV file. */
enum master_mix_wav_open_result {
	MASTER_MIX_WAV_OPEN_OK = 0,
	/** The file already exists; it was left untouched. */
	MASTER_MIX_WAV_OPEN_EXISTS,
	/** Invalid arguments, an invalid path or an I/O error. */
	MASTER_MIX_WAV_OPEN_ERROR,
};

#define MASTER_MIX_WAV_MAX_CHANNELS 8

/**
 * Streaming WAV writer (RIFF/WAVE).
 *
 * Float32 files carry a fact chunk and format tag 3 (IEEE float); PCM16 and
 * PCM24 use format tag 1. The header is rewritten with the current sizes on
 * every refresh and on finalize, so a file stopped without a finalize still
 * has a header that describes the bytes written up to the last refresh.
 * Call only from one thread (the recorder's writer thread, or a unit test).
 */
struct master_mix_wav {
	FILE *file;
	uint32_t sample_rate;
	unsigned channels;
	enum master_mix_wav_format format;
	/** Bytes of sample data written successfully. */
	uint64_t data_bytes;
	/** Frames written successfully. */
	uint64_t frames;
	/** Maximum sample data bytes per file; 0 means the RIFF limit.
	 *  Tests may set a smaller value to exercise the split path. */
	uint64_t max_data_bytes;
	/** Set after a failed write or header update; no more data is written. */
	bool failed;
	/** Set when a write was refused because the RIFF size limit (4 GB)
	 *  would be exceeded; the data and header written so far stay valid. */
	bool limit_reached;
	/** Set once finalize() closed the file. */
	bool finalized;
};

/**
 * Exclusively creates @p path and writes an empty WAV header. Returns
 * MASTER_MIX_WAV_OPEN_EXISTS when the file already exists (it is not
 * modified), MASTER_MIX_WAV_OPEN_ERROR on invalid arguments or an I/O error.
 * @p path is interpreted as UTF-8 on every platform.
 *
 * If the header cannot be written after the file was created, the file is
 * closed and removed again.
 */
enum master_mix_wav_open_result master_mix_wav_open(
	struct master_mix_wav *wav, const char *path, uint32_t sample_rate,
	unsigned channels, enum master_mix_wav_format format);

/**
 * Converts and writes @p frames interleaved float frames. Arbitrary block
 * sizes are accepted (small blocks and blocks larger than the internal chunk).
 * Returns false and marks the writer failed if the file cannot be written;
 * the header stays valid for the data that was written before the failure.
 */
bool master_mix_wav_write(struct master_mix_wav *wav, const float *interleaved,
			  size_t frames);

/**
 * Rewrites the RIFF/fact/data sizes from the bytes written so far and flushes
 * the file, so the file on disk is a valid WAV even before finalize(). Returns
 * false and marks the writer failed if the update cannot be written.
 */
bool master_mix_wav_refresh_header(struct master_mix_wav *wav);

/**
 * Writes the final header with the complete sizes, flushes and closes the
 * file. Safe to call after a failed write or twice; returns false if any
 * header update, write or close failed.
 */
bool master_mix_wav_finalize(struct master_mix_wav *wav);

#ifdef __cplusplus
}
#endif
