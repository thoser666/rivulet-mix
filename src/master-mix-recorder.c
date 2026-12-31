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

#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS
#endif

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <pthread.h>
#endif
#include <sys/stat.h>

#include "master-mix-recorder.h"
#include "master-mix-ring.h"

#if defined(_MSC_VER)
#include <intrin.h>
#endif

#define RECORDER_CHUNK_FRAMES 1024
#define RECORDER_SLEEP_MS 5
#define RECORDER_PATH_ATTEMPTS 100

struct master_mix_recorder {
	/* 64-bit atomics kept first for alignment; see master-mix-ring.c. */
	volatile long long stop_requested;
	volatile long long failed_code;
	struct master_mix_ring ring;
	struct master_mix_wav wav;
	char dir[MASTER_MIX_RECORDER_PATH_MAX];
	time_t start_time;
	unsigned suffix;
	uint64_t data_limit;
	char path[MASTER_MIX_RECORDER_PATH_MAX];
#if defined(_WIN32)
	CRITICAL_SECTION path_mutex;
#else
	pthread_mutex_t path_mutex;
#endif
#if defined(_WIN32)
	HANDLE thread;
#else
	pthread_t thread;
#endif
	bool thread_started;
};

/* Same platform split as master-mix-ring.c. */

static long long recorder_load(const volatile long long *value)
{
#if defined(_MSC_VER)
	return (long long)_InterlockedCompareExchange64(
		(volatile __int64 *)value, 0, 0);
#else
	return __atomic_load_n(value, __ATOMIC_ACQUIRE);
#endif
}

static void recorder_store(volatile long long *value, long long next)
{
#if defined(_MSC_VER)
	_InterlockedExchange64((volatile __int64 *)value, (__int64)next);
#else
	__atomic_store_n(value, next, __ATOMIC_RELEASE);
#endif
}

static void recorder_path_lock(struct master_mix_recorder *recorder)
{
#if defined(_WIN32)
	EnterCriticalSection(&recorder->path_mutex);
#else
	pthread_mutex_lock(&recorder->path_mutex);
#endif
}

static void recorder_path_unlock(struct master_mix_recorder *recorder)
{
#if defined(_WIN32)
	LeaveCriticalSection(&recorder->path_mutex);
#else
	pthread_mutex_unlock(&recorder->path_mutex);
#endif
}

static void recorder_path_lock_init(struct master_mix_recorder *recorder)
{
#if defined(_WIN32)
	InitializeCriticalSection(&recorder->path_mutex);
#else
	pthread_mutex_init(&recorder->path_mutex, NULL);
#endif
}

static void recorder_path_lock_destroy(struct master_mix_recorder *recorder)
{
#if defined(_WIN32)
	DeleteCriticalSection(&recorder->path_mutex);
#else
	pthread_mutex_destroy(&recorder->path_mutex);
#endif
}

static void recorder_sleep_ms(unsigned ms)
{
#if defined(_WIN32)
	Sleep(ms);
#else
	struct timespec ts;
	ts.tv_sec = (time_t)(ms / 1000);
	ts.tv_nsec = (long)(ms % 1000) * 1000000L;
	nanosleep(&ts, NULL);
#endif
}

#if defined(_WIN32)
/* The dock passes paths as UTF-8, so the Win32 calls need UTF-16 to handle
 * umlauts and other characters outside the ANSI code page. */
static wchar_t *recorder_utf8_to_wide(const char *text)
{
	if (!text)
		return NULL;
	const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
					       text, -1, NULL, 0);
	if (length <= 0)
		return NULL;
	wchar_t *wide = malloc((size_t)length * sizeof(wchar_t));
	if (!wide)
		return NULL;
	if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1,
				wide, length) <= 0) {
		free(wide);
		return NULL;
	}
	return wide;
}
#endif

static bool recorder_dir_exists(const char *dir)
{
#if defined(_WIN32)
	wchar_t *wide = recorder_utf8_to_wide(dir);
	if (!wide)
		return false;
	const DWORD attributes = GetFileAttributesW(wide);
	free(wide);
	return attributes != INVALID_FILE_ATTRIBUTES &&
	       (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
#else
	struct stat st;
	return stat(dir, &st) == 0 && S_ISDIR(st.st_mode);
#endif
}

static void recorder_remove_file(const char *path)
{
#if defined(_WIN32)
	wchar_t *wide = recorder_utf8_to_wide(path);
	if (wide) {
		DeleteFileW(wide);
		free(wide);
	}
#else
	remove(path);
#endif
}

bool master_mix_recorder_build_path(const char *dir, time_t now,
				    unsigned suffix, char *out,
				    size_t out_size)
{
	if (!dir || !*dir || !out || out_size == 0)
		return false;

	struct tm tm;
#if defined(_MSC_VER)
	if (localtime_s(&tm, &now) != 0)
		return false;
#else
	const struct tm *tmp = localtime(&now);
	if (!tmp)
		return false;
	tm = *tmp;
#endif

	char name[160];
	int written;
	if (suffix == 0) {
		written = snprintf(name, sizeof(name),
				   "rivulet-mix-bus-%04d%02d%02d-%02d%02d%02d.wav",
				   tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
				   tm.tm_hour, tm.tm_min, tm.tm_sec);
	} else {
		written = snprintf(
			name, sizeof(name),
			"rivulet-mix-bus-%04d%02d%02d-%02d%02d%02d-%u.wav",
			tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
			tm.tm_hour, tm.tm_min, tm.tm_sec, suffix);
	}
	if (written <= 0 || (size_t)written >= sizeof(name))
		return false;

	const size_t dir_len = strlen(dir);
	const bool has_separator =
		dir[dir_len - 1] == '/' || dir[dir_len - 1] == '\\';
	const int total = snprintf(out, out_size, has_separator ? "%s%s" : "%s/%s",
				   dir, name);
	if (total <= 0 || (size_t)total >= out_size) {
		out[0] = '\0';
		return false;
	}
	return true;
}

/* A refused WAV write is either the 4 GB RIFF size limit or a real I/O
 * error; the WAV writer tells them apart. */
static long long recorder_wav_error(const struct master_mix_recorder *recorder)
{
	return recorder->wav.limit_reached
		       ? MASTER_MIX_RECORDER_ERROR_SIZE_LIMIT
		       : MASTER_MIX_RECORDER_ERROR_WRITE_FAILED;
}

/* Closes the current file at the size limit and opens the next numbered one.
 * The writer thread calls this with the WAV struct in its limit-reached state:
 * finalize() writes the header for the frames received so far and closes the
 * old file. Returns false if no new file could be created; callers then report
 * the size-limit stop. */
static bool recorder_split(struct master_mix_recorder *recorder)
{
	const uint32_t sample_rate = recorder->wav.sample_rate;
	const unsigned channels = recorder->wav.channels;
	const enum master_mix_wav_format format = recorder->wav.format;
	(void)master_mix_wav_finalize(&recorder->wav);

	unsigned suffix = recorder->suffix;
	for (unsigned attempt = 0; attempt < RECORDER_PATH_ATTEMPTS; attempt++) {
		if (suffix == UINT_MAX)
			return false;
		suffix++;
		char next_path[MASTER_MIX_RECORDER_PATH_MAX];
		if (!master_mix_recorder_build_path(
			    recorder->dir, recorder->start_time, suffix,
			    next_path, sizeof(next_path)))
			return false;
		const enum master_mix_wav_open_result result =
			master_mix_wav_open(&recorder->wav, next_path,
					    sample_rate, channels, format);
		if (result == MASTER_MIX_WAV_OPEN_OK) {
			recorder->wav.max_data_bytes = recorder->data_limit;
			recorder_path_lock(recorder);
			memcpy(recorder->path, next_path,
			       sizeof(recorder->path));
			recorder->suffix = suffix;
			recorder_path_unlock(recorder);
			return true;
		}
		if (result != MASTER_MIX_WAV_OPEN_EXISTS)
			return false;
	}
	return false;
}

/* Writes one drained chunk. At the WAV size limit the recorder splits to a
 * new file and writes the same frames there, so no frame is lost or duplicated
 * at the boundary between two files. */
static bool recorder_write_chunk(struct master_mix_recorder *recorder,
				 const float *frames, size_t count)
{
	if (master_mix_wav_write(&recorder->wav, frames, count))
		return true;
	if (!recorder->wav.limit_reached)
		return false;
	if (!recorder_split(recorder)) {
		/* Keep the size-limit error even after the failed open reset the
		 * WAV struct: the current file is valid and stopped at the limit. */
		recorder->wav.limit_reached = true;
		return false;
	}
	return master_mix_wav_write(&recorder->wav, frames, count);
}

static void recorder_writer_main(struct master_mix_recorder *recorder)
{
	float scratch[RECORDER_CHUNK_FRAMES * MASTER_MIX_WAV_MAX_CHANNELS];
	time_t last_refresh = time(NULL);

	for (;;) {
		const bool stopping =
			recorder_load(&recorder->stop_requested) != 0;
		const size_t got = master_mix_ring_read(
			&recorder->ring, scratch, RECORDER_CHUNK_FRAMES);
		if (got > 0) {
			if (!recorder_write_chunk(recorder, scratch, got)) {
				recorder_store(&recorder->failed_code,
					       recorder_wav_error(recorder));
				break;
			}
			if (!stopping) {
				const time_t now = time(NULL);
				if (now != last_refresh) {
					last_refresh = now;
					if (!master_mix_wav_refresh_header(
						    &recorder->wav)) {
						recorder_store(
							&recorder->failed_code,
							MASTER_MIX_RECORDER_ERROR_WRITE_FAILED);
						break;
					}
				}
			}
			/* Drain what is there without sleeping. */
			continue;
		}
		if (stopping)
			break;
		recorder_sleep_ms(RECORDER_SLEEP_MS);
	}

	/* On a clean stop, write what is still in the ring before the final
	 * header update. After a write error there is nothing more to do. */
	if (recorder_load(&recorder->failed_code) == 0) {
		for (;;) {
			const size_t got = master_mix_ring_read(
				&recorder->ring, scratch, RECORDER_CHUNK_FRAMES);
			if (got == 0)
				break;
			if (!recorder_write_chunk(recorder, scratch, got)) {
				recorder_store(&recorder->failed_code,
					       recorder_wav_error(recorder));
				break;
			}
		}
	}

	if (!master_mix_wav_finalize(&recorder->wav) &&
	    recorder_load(&recorder->failed_code) == 0)
		recorder_store(&recorder->failed_code,
			       MASTER_MIX_RECORDER_ERROR_WRITE_FAILED);
}

#if defined(_WIN32)
static DWORD WINAPI recorder_thread_entry(LPVOID arg)
{
	recorder_writer_main((struct master_mix_recorder *)arg);
	return 0;
}
#else
static void *recorder_thread_entry(void *arg)
{
	recorder_writer_main((struct master_mix_recorder *)arg);
	return NULL;
}
#endif

static bool recorder_thread_start(struct master_mix_recorder *recorder)
{
#if defined(_WIN32)
	recorder->thread =
		CreateThread(NULL, 0, recorder_thread_entry, recorder, 0, NULL);
	return recorder->thread != NULL;
#else
	return pthread_create(&recorder->thread, NULL, recorder_thread_entry,
			      recorder) == 0;
#endif
}

/* Ring sized for about two seconds at the mix rate, rounded up to a power of
 * two (at least 65536 frames). */
static size_t recorder_ring_capacity(uint32_t sample_rate)
{
	size_t capacity = 65536;
	size_t target = (size_t)sample_rate * 2;
	const size_t maximum = 1u << 20;
	if (target > maximum)
		target = maximum;
	while (capacity < target && capacity < maximum)
		capacity <<= 1;
	return capacity;
}

struct master_mix_recorder *master_mix_recorder_start(
	const char *dir, uint32_t sample_rate, unsigned channels,
	enum master_mix_wav_format format,
	enum master_mix_recorder_error *out_error, char *out_path,
	size_t out_path_size)
{
	if (out_error)
		*out_error = MASTER_MIX_RECORDER_ERROR_NONE;
	if (out_path && out_path_size > 0)
		out_path[0] = '\0';

	if (!dir || !*dir || !recorder_dir_exists(dir)) {
		if (out_error)
			*out_error = MASTER_MIX_RECORDER_ERROR_FOLDER_MISSING;
		if (out_path && out_path_size > 0 && dir)
			snprintf(out_path, out_path_size, "%s", dir);
		return NULL;
	}

	struct master_mix_recorder *recorder = calloc(1, sizeof(*recorder));
	if (!recorder) {
		if (out_error)
			*out_error = MASTER_MIX_RECORDER_ERROR_OPEN_FAILED;
		return NULL;
	}
	if (!master_mix_ring_init(&recorder->ring, channels,
				  recorder_ring_capacity(sample_rate))) {
		free(recorder);
		if (out_error)
			*out_error = MASTER_MIX_RECORDER_ERROR_OPEN_FAILED;
		return NULL;
	}

	/* The WAV writer creates the file exclusively, so two recorders (or a
	 * file created in the same second) can never truncate each other: on a
	 * collision the next numeric suffix is tried. */
	const time_t start_time = time(NULL);
	snprintf(recorder->dir, sizeof(recorder->dir), "%s", dir);
	recorder->start_time = start_time;
	bool path_ok = false;
	unsigned chosen_suffix = 0;
	for (unsigned suffix = 0; suffix < RECORDER_PATH_ATTEMPTS; suffix++) {
		if (!master_mix_recorder_build_path(
			    dir, start_time, suffix, recorder->path,
			    sizeof(recorder->path)))
			break;
		const enum master_mix_wav_open_result result =
			master_mix_wav_open(&recorder->wav, recorder->path,
					    sample_rate, channels, format);
		if (result == MASTER_MIX_WAV_OPEN_OK) {
			path_ok = true;
			chosen_suffix = suffix;
			break;
		}
		if (result != MASTER_MIX_WAV_OPEN_EXISTS)
			break;
	}
	if (!path_ok) {
		if (out_error)
			*out_error = MASTER_MIX_RECORDER_ERROR_OPEN_FAILED;
		if (out_path && out_path_size > 0) {
			const char *attempted = recorder->path[0] ? recorder->path
								  : dir;
			snprintf(out_path, out_path_size, "%s", attempted);
		}
		master_mix_ring_free(&recorder->ring);
		free(recorder);
		return NULL;
	}

	recorder->suffix = chosen_suffix;
	recorder->wav.max_data_bytes = recorder->data_limit;
	recorder_path_lock_init(recorder);
	if (!recorder_thread_start(recorder)) {
		if (out_error)
			*out_error = MASTER_MIX_RECORDER_ERROR_OPEN_FAILED;
		if (out_path && out_path_size > 0)
			snprintf(out_path, out_path_size, "%s",
				 recorder->path);
		recorder_path_lock_destroy(recorder);
		(void)master_mix_wav_finalize(&recorder->wav);
		recorder_remove_file(recorder->path);
		master_mix_ring_free(&recorder->ring);
		free(recorder);
		return NULL;
	}
	recorder->thread_started = true;

	if (out_path && out_path_size > 0)
		snprintf(out_path, out_path_size, "%s", recorder->path);
	return recorder;
}

void master_mix_recorder_push(struct master_mix_recorder *recorder,
			      const float *const *planes, size_t frames)
{
	if (!recorder || frames == 0)
		return;
	if (recorder_load(&recorder->failed_code) != 0)
		return;
	(void)master_mix_ring_push_planar(&recorder->ring, planes, frames);
}

void master_mix_recorder_stop(struct master_mix_recorder *recorder)
{
	if (!recorder)
		return;
	recorder_store(&recorder->stop_requested, 1);
	if (recorder->thread_started) {
#if defined(_WIN32)
		WaitForSingleObject(recorder->thread, INFINITE);
		CloseHandle(recorder->thread);
		recorder->thread = NULL;
#else
		pthread_join(recorder->thread, NULL);
#endif
		recorder->thread_started = false;
	}
	if (recorder->wav.file)
		(void)master_mix_wav_finalize(&recorder->wav);
}

void master_mix_recorder_destroy(struct master_mix_recorder *recorder)
{
	if (!recorder)
		return;
	master_mix_recorder_stop(recorder);
	recorder_path_lock_destroy(recorder);
	master_mix_ring_free(&recorder->ring);
	free(recorder);
}

void master_mix_recorder_copy_path(struct master_mix_recorder *recorder,
				   char *out, size_t out_size)
{
	if (!out || out_size == 0)
		return;
	out[0] = '\0';
	if (!recorder)
		return;
	recorder_path_lock(recorder);
	const size_t length = strlen(recorder->path);
	const size_t copy = length < out_size ? length : out_size - 1;
	memcpy(out, recorder->path, copy);
	out[copy] = '\0';
	recorder_path_unlock(recorder);
}

void master_mix_recorder_set_data_limit(struct master_mix_recorder *recorder,
					uint64_t max_data_bytes)
{
	if (!recorder || max_data_bytes == 0)
		return;
	recorder->data_limit = max_data_bytes;
	recorder->wav.max_data_bytes = max_data_bytes;
}

bool master_mix_recorder_failed(const struct master_mix_recorder *recorder,
				enum master_mix_recorder_error *out_error)
{
	if (out_error)
		*out_error = MASTER_MIX_RECORDER_ERROR_NONE;
	if (!recorder)
		return false;
	const long long code = recorder_load(&recorder->failed_code);
	if (code == 0)
		return false;
	if (out_error)
		*out_error = (enum master_mix_recorder_error)code;
	return true;
}

const char *
master_mix_recorder_path(const struct master_mix_recorder *recorder)
{
	return recorder ? recorder->path : "";
}

uint64_t
master_mix_recorder_frames(const struct master_mix_recorder *recorder)
{
	return recorder ? recorder->wav.frames : 0;
}

uint64_t master_mix_recorder_dropped_frames(
	const struct master_mix_recorder *recorder)
{
	return recorder
		       ? master_mix_ring_dropped_frames(&recorder->ring)
		       : 0;
}
