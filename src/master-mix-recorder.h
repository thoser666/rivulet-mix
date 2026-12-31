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
#include <stddef.h>
#include <stdint.h>
#include <time.h>

#include "master-mix-wav.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Buffer for a recording path, including the terminating NUL. */
#define MASTER_MIX_RECORDER_PATH_MAX 1024

enum master_mix_recorder_error {
	MASTER_MIX_RECORDER_ERROR_NONE = 0,
	MASTER_MIX_RECORDER_ERROR_FOLDER_MISSING,
	MASTER_MIX_RECORDER_ERROR_OPEN_FAILED,
	MASTER_MIX_RECORDER_ERROR_WRITE_FAILED,
	/** The WAV RIFF size limit (4 GB) was reached; the file is valid. */
	MASTER_MIX_RECORDER_ERROR_SIZE_LIMIT,
};

/**
 * One active recording: the ring the audio thread pushes into, the WAV writer
 * and the writer thread that drains the ring, converts and writes to disk.
 *
 * OBS-free on purpose (Win32 threads on Windows, pthreads elsewhere), so the
 * integration tests exercise it against real files without an OBS SDK.
 */
struct master_mix_recorder;

/**
 * Builds the recording path for @p dir and @p now:
 * rivulet-mix-bus-YYYYMMDD-HHMMSS.wav, with a numeric suffix for non-zero
 * @p suffix values. Returns false if the path does not fit or the time cannot
 * be converted.
 */
bool master_mix_recorder_build_path(const char *dir, time_t now,
				    unsigned suffix, char *out,
				    size_t out_size);

/**
 * Checks the folder, picks a free file name, creates the WAV file exclusively
 * (a collision tries the next numeric suffix) and starts the writer thread.
 * @p dir is UTF-8 on every platform. On failure returns NULL, sets
 * @p out_error and, when available, fills @p out_path with the attempted
 * path. On success @p out_path receives the active file path. UI thread only
 * (allocates and opens files).
 */
struct master_mix_recorder *master_mix_recorder_start(
	const char *dir, uint32_t sample_rate, unsigned channels,
	enum master_mix_wav_format format,
	enum master_mix_recorder_error *out_error, char *out_path,
	size_t out_path_size);

/**
 * Audio thread: copies the planar float bus into the ring. No locks, no
 * allocation, no file I/O. Does nothing after the writer thread failed.
 */
void master_mix_recorder_push(struct master_mix_recorder *recorder,
			      const float *const *planes, size_t frames);

/**
 * Stops the writer thread (draining the remaining ring first), finalizes and
 * closes the WAV file. Must only be called after the recorder was detached
 * from the audio thread. Does not free the recorder.
 */
void master_mix_recorder_stop(struct master_mix_recorder *recorder);

/** Stops (if still running), finalizes and frees the recorder. */
void master_mix_recorder_destroy(struct master_mix_recorder *recorder);

/** True once the writer thread hit a write error. */
bool master_mix_recorder_failed(const struct master_mix_recorder *recorder,
				enum master_mix_recorder_error *out_error);

/**
 * Copies the current active file path into @p out (thread-safe; call from
 * the UI thread while the writer may split to a new file).
 */
void master_mix_recorder_copy_path(struct master_mix_recorder *recorder,
				   char *out, size_t out_size);

/**
 * Test hook: lowers the per-file sample data limit so tests can exercise
 * the automatic split without writing 4 GB. Call before the first push.
 * Zero is ignored (keep the default RIFF limit).
 */
void master_mix_recorder_set_data_limit(struct master_mix_recorder *recorder,
					uint64_t max_data_bytes);

/**
 * Active (or last) file path; empty string for NULL. Call only after
 * master_mix_recorder_stop(); the writer thread updates the path when it
 * splits, so live readers use master_mix_recorder_copy_path().
 */
const char *master_mix_recorder_path(const struct master_mix_recorder *recorder);

/** Frames written to the file; read after master_mix_recorder_stop(). */
uint64_t
master_mix_recorder_frames(const struct master_mix_recorder *recorder);

/** Frames dropped because the ring was full. */
uint64_t
master_mix_recorder_dropped_frames(const struct master_mix_recorder *recorder);

#ifdef __cplusplus
}
#endif
