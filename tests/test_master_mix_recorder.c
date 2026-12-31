/*
 * Integration tests for the recorder writer thread (src/master-mix-recorder.c)
 *
 * Uses real temporary WAV files in the current directory and the real ring
 * and WAV writer, with no OBS dependency. Covers path building, several push
 * blocks, ring wraparound, exclusive file creation and a write error inside
 * the writer thread.
 *
 * Copyright (C) 2026 Steffen Brumm
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS
#endif

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <signal.h>
#include <sys/resource.h>
#include <time.h>
#endif

#include "master-mix-recorder.h"

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond)                                                          \
	do {                                                                 \
		g_checks++;                                                  \
		if (!(cond)) {                                               \
			g_failures++;                                        \
			fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__,       \
				__LINE__, #cond);                            \
		}                                                            \
	} while (0)

#define CHECK_NEAR(a, b, eps)                                                \
	do {                                                                 \
		g_checks++;                                                  \
		const double _a = (a);                                       \
		const double _b = (b);                                       \
		if (fabs(_a - _b) > (eps)) {                                 \
			g_failures++;                                        \
			fprintf(stderr,                                      \
				"FAIL %s:%d: |%g - %g| > %g\n", __FILE__,    \
				__LINE__, _a, _b, (double)(eps));            \
		}                                                            \
	} while (0)

static void test_sleep_ms(unsigned ms)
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

static uint32_t rd_u32(const unsigned char *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
	       ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static float rd_f32(const unsigned char *p)
{
	const uint32_t bits = rd_u32(p);
	float value;
	memcpy(&value, &bits, sizeof(value));
	return value;
}

static unsigned char *read_file(const char *path, size_t *out_len)
{
	FILE *file = fopen(path, "rb");
	if (!file)
		return NULL;
	if (fseek(file, 0, SEEK_END) != 0) {
		fclose(file);
		return NULL;
	}
	const long length = ftell(file);
	if (length < 0 || fseek(file, 0, SEEK_SET) != 0) {
		fclose(file);
		return NULL;
	}
	unsigned char *data = malloc((size_t)length + 1);
	if (!data) {
		fclose(file);
		return NULL;
	}
	const size_t got = fread(data, 1, (size_t)length, file);
	fclose(file);
	if (got != (size_t)length) {
		free(data);
		return NULL;
	}
	*out_len = got;
	return data;
}

static float frame_value(size_t frame)
{
	return (float)((int)(frame % 1000) - 500) / 1000.0f;
}

static void test_build_path(void)
{
	char out[MASTER_MIX_RECORDER_PATH_MAX];
	CHECK(!master_mix_recorder_build_path(NULL, 0, 0, out, sizeof(out)));
	CHECK(!master_mix_recorder_build_path(".", 0, 0, NULL, sizeof(out)));
	CHECK(!master_mix_recorder_build_path(".", 0, 0, out, 0));
	CHECK(!master_mix_recorder_build_path("", 0, 0, out, sizeof(out)));

	const time_t now = 1767225600; /* fixed instant */
	CHECK(master_mix_recorder_build_path("/tmp/rec", now, 0, out,
					     sizeof(out)));
	CHECK(strstr(out, "rivulet-mix-bus-") != NULL);
	CHECK(strstr(out, ".wav") != NULL);
	CHECK(strstr(out, "/tmp/rec/rivulet-mix-bus-") == out);
	CHECK(strstr(out, "-0.wav") == NULL);

	CHECK(master_mix_recorder_build_path("/tmp/rec/", now, 7, out,
					     sizeof(out)));
	CHECK(strstr(out, "//") == NULL);
	CHECK(strstr(out, "/rivulet-mix-bus-") != NULL);
	CHECK(strstr(out, "-7.wav") != NULL);

	char tiny[12];
	tiny[0] = 'x';
	CHECK(!master_mix_recorder_build_path("/tmp/rec", now, 0, tiny,
					      sizeof(tiny)));
	CHECK(tiny[0] == '\0');
}

static void test_partial_blocks(void)
{
	enum master_mix_recorder_error error = MASTER_MIX_RECORDER_ERROR_NONE;
	char path[MASTER_MIX_RECORDER_PATH_MAX];
	struct master_mix_recorder *recorder = master_mix_recorder_start(
		".", 48000, 2, MASTER_MIX_WAV_FLOAT32, &error, path,
		sizeof(path));
	CHECK(recorder != NULL);
	if (!recorder)
		return;

	/* Blocks smaller than the writer chunk (1024 frames) and a total that
	 * is not a multiple of it: the writer drains fewer frames than its
	 * scratch buffer holds and writes a partial WAV data block. */
	const size_t blocks[] = {1, 2, 100, 300};
	size_t total = 0;
	for (size_t b = 0; b < sizeof(blocks) / sizeof(blocks[0]); b++) {
		const size_t count = blocks[b];
		float left[300];
		float right[300];
		for (size_t i = 0; i < count; i++) {
			const float value = frame_value(total + i);
			left[i] = value;
			right[i] = -value;
		}
		const float *planes[2] = {left, right};
		master_mix_recorder_push(recorder, planes, count);
		total += count;
	}
	CHECK(total == 403);

	/* Stop right away, before the writer has necessarily woken up: the
	 * stop path has to drain the partial block completely. */
	master_mix_recorder_stop(recorder);
	CHECK(!master_mix_recorder_failed(recorder, &error));
	CHECK(master_mix_recorder_frames(recorder) == total);
	CHECK(master_mix_recorder_dropped_frames(recorder) == 0);
	master_mix_recorder_destroy(recorder);

	const size_t expected_bytes = total * 2u * 4u;
	size_t length = 0;
	unsigned char *data = read_file(path, &length);
	CHECK(data != NULL);
	if (data) {
		CHECK(length == 56 + expected_bytes);
		if (length == 56 + expected_bytes) {
			CHECK(rd_u32(data + 44) == (uint32_t)total);
			CHECK(rd_u32(data + 52) == (uint32_t)expected_bytes);
			for (size_t i = 0; i < total; i++) {
				const float expected = frame_value(i);
				CHECK_NEAR(rd_f32(data + 56 + i * 8), expected,
					   1e-6);
				CHECK_NEAR(rd_f32(data + 56 + i * 8 + 4),
					   -expected, 1e-6);
			}
		}
		free(data);
	}
	remove(path);
}

static void test_multiple_blocks(void)
{
	enum master_mix_recorder_error error = MASTER_MIX_RECORDER_ERROR_NONE;
	char path[MASTER_MIX_RECORDER_PATH_MAX];
	struct master_mix_recorder *recorder = master_mix_recorder_start(
		".", 48000, 2, MASTER_MIX_WAV_FLOAT32, &error, path,
		sizeof(path));
	CHECK(recorder != NULL);
	if (!recorder)
		return;
	CHECK(error == MASTER_MIX_RECORDER_ERROR_NONE);
	CHECK(path[0] != '\0');

	/* Several blocks with different sizes, including one, a size below
	 * and above the writer chunk and the ring's read size. */
	const size_t blocks[] = {1, 7, 1023, 1024, 1500, 3000};
	size_t total = 0;
	for (size_t b = 0; b < sizeof(blocks) / sizeof(blocks[0]); b++) {
		const size_t count = blocks[b];
		float *left = malloc(count * sizeof(float));
		float *right = malloc(count * sizeof(float));
		CHECK(left != NULL && right != NULL);
		if (left && right) {
			for (size_t i = 0; i < count; i++) {
				const float value = frame_value(total + i);
				left[i] = value;
				right[i] = -value;
			}
			const float *planes[2] = {left, right};
			master_mix_recorder_push(recorder, planes, count);
			total += count;
		}
		free(left);
		free(right);
	}

	master_mix_recorder_stop(recorder);
	CHECK(!master_mix_recorder_failed(recorder, &error));
	CHECK(master_mix_recorder_frames(recorder) == total);
	CHECK(master_mix_recorder_dropped_frames(recorder) == 0);
	master_mix_recorder_destroy(recorder);

	const size_t expected_bytes = total * 2u * 4u;
	size_t length = 0;
	unsigned char *data = read_file(path, &length);
	CHECK(data != NULL);
	if (data) {
		CHECK(length == 56 + expected_bytes);
		if (length >= 56) {
			CHECK(memcmp(data, "RIFF", 4) == 0);
			CHECK(memcmp(data + 8, "WAVE", 4) == 0);
			CHECK(rd_u32(data + 44) == (uint32_t)total);
			CHECK(rd_u32(data + 52) == (uint32_t)expected_bytes);
		}
		if (length == 56 + expected_bytes) {
			size_t mismatches = 0;
			for (size_t i = 0; i < total; i++) {
				const float expected = frame_value(i);
				const float left =
					rd_f32(data + 56 + i * 8);
				const float right =
					rd_f32(data + 56 + i * 8 + 4);
				if (fabsf(left - expected) > 1e-6f ||
				    fabsf(right + expected) > 1e-6f)
					mismatches++;
			}
			CHECK(mismatches == 0);
		}
		free(data);
	}
	remove(path);
}

static void test_ring_wraparound(void)
{
	enum master_mix_recorder_error error = MASTER_MIX_RECORDER_ERROR_NONE;
	char path[MASTER_MIX_RECORDER_PATH_MAX];
	struct master_mix_recorder *recorder = master_mix_recorder_start(
		".", 48000, 2, MASTER_MIX_WAV_FLOAT32, &error, path,
		sizeof(path));
	CHECK(recorder != NULL);
	if (!recorder)
		return;

	/* The ring holds 131072 frames at 48 kHz; push 200000 frames so the
	 * read/write counters wrap past the capacity while the writer drains.
	 * Pacing keeps the producer from overrunning the ring. */
	const size_t block = 1000;
	const size_t total = 200000;
	float left[1000];
	float right[1000];
	for (size_t done = 0; done < total; done += block) {
		for (size_t i = 0; i < block; i++) {
			const float value = frame_value(done + i);
			left[i] = value;
			right[i] = -value;
		}
		const float *planes[2] = {left, right};
		master_mix_recorder_push(recorder, planes, block);
		test_sleep_ms(2);
	}
	/* Let the writer finish draining before the stop. */
	test_sleep_ms(20);

	master_mix_recorder_stop(recorder);
	CHECK(!master_mix_recorder_failed(recorder, &error));
	CHECK(master_mix_recorder_dropped_frames(recorder) == 0);
	CHECK(master_mix_recorder_frames(recorder) == total);
	master_mix_recorder_destroy(recorder);

	const size_t expected_bytes = total * 2u * 4u;
	size_t length = 0;
	unsigned char *data = read_file(path, &length);
	CHECK(data != NULL);
	if (data) {
		CHECK(length == 56 + expected_bytes);
		if (length == 56 + expected_bytes) {
			size_t mismatches = 0;
			for (size_t i = 0; i < total; i++) {
				const float expected = frame_value(i);
				const float l =
					rd_f32(data + 56 + i * 8);
				const float r =
					rd_f32(data + 56 + i * 8 + 4);
				if (fabsf(l - expected) > 1e-6f ||
				    fabsf(r + expected) > 1e-6f)
					mismatches++;
			}
			CHECK(mismatches == 0);
		}
		free(data);
	}
	remove(path);
}

static void test_auto_split(void)
{
	enum master_mix_recorder_error error = MASTER_MIX_RECORDER_ERROR_NONE;
	char path[MASTER_MIX_RECORDER_PATH_MAX];
	struct master_mix_recorder *recorder = master_mix_recorder_start(
		".", 48000, 2, MASTER_MIX_WAV_FLOAT32, &error, path,
		sizeof(path));
	CHECK(recorder != NULL);
	if (!recorder)
		return;

	/* One writer chunk is 1024 frames (8192 bytes). A 9000-byte limit
	 * lets one chunk fit per file, so every following chunk has to split
	 * into the next numbered file. */
	const uint64_t limit = 9000;
	master_mix_recorder_set_data_limit(recorder, limit);

	static char files[8][MASTER_MIX_RECORDER_PATH_MAX];
	int file_count = 0;
	master_mix_recorder_copy_path(recorder, files[0], sizeof(files[0]));
	CHECK(strcmp(files[0], path) == 0);
	if (files[0][0] != '\0')
		file_count = 1;

	const size_t block = 1024;
	const size_t blocks = 5;
	float left[1024];
	float right[1024];
	for (size_t b = 0; b < blocks; b++) {
		for (size_t i = 0; i < block; i++) {
			const float value = (float)(b * block + i);
			left[i] = value;
			right[i] = -value;
		}
		const float *planes[2] = {left, right};
		master_mix_recorder_push(recorder, planes, block);

		/**
		 * After the first chunk every chunk forces a split; wait until
		 * the writer published the new path so no file is missed.
		 */
		if (b == 0)
			continue;
		char current[MASTER_MIX_RECORDER_PATH_MAX];
		bool changed = false;
		for (int wait = 0; wait < 1000 && !changed; wait++) {
			master_mix_recorder_copy_path(recorder, current,
						       sizeof(current));
			changed = file_count > 0 &&
				  strcmp(current, files[file_count - 1]) !=
					  0;
			if (!changed)
				test_sleep_ms(5);
		}
		CHECK(changed);
		if (changed && file_count < 8) {
			snprintf(files[file_count], sizeof(files[file_count]),
				 "%s", current);
			file_count++;
		}
	}

	master_mix_recorder_stop(recorder);
	CHECK(!master_mix_recorder_failed(recorder, &error));
	CHECK(master_mix_recorder_dropped_frames(recorder) == 0);
	CHECK(master_mix_recorder_frames(recorder) == block);
	CHECK(file_count == (int)blocks);
	master_mix_recorder_destroy(recorder);

	/* Every file is a valid WAV with one chunk. Reading the files in order
	 * must give one uninterrupted sequence of frames across all files. */
	size_t global_frame = 0;
	for (int f = 0; f < file_count; f++) {
		size_t length = 0;
		unsigned char *data = read_file(files[f], &length);
		CHECK(data != NULL);
		if (data) {
			CHECK(length == 56 + block * 2u * 4u);
			if (length == 56 + block * 2u * 4u) {
				CHECK(memcmp(data, "RIFF", 4) == 0);
				CHECK(memcmp(data + 8, "WAVE", 4) == 0);
				CHECK(rd_u32(data + 44) == block);
				CHECK(rd_u32(data + 52) == block * 2u * 4u);
				size_t mismatches = 0;
				for (size_t i = 0; i < block; i++) {
					const float expected =
						(float)global_frame;
					const float l = rd_f32(data + 56 + i * 8);
					const float r =
						rd_f32(data + 56 + i * 8 + 4);
					if (l != expected || r != -expected)
						mismatches++;
					global_frame++;
				}
				CHECK(mismatches == 0);
			}
			free(data);
		}
		remove(files[f]);
	}
	CHECK(global_frame == blocks * block);
}

static void test_exclusive_file_names(void)
{
	/* Pre-create every name the recorder could pick in the next seconds
	 * (suffixes 0..5). A collision must move to the next suffix and leave
	 * every existing file untouched. */
	const time_t now = time(NULL);
	static char placeholders[80][MASTER_MIX_RECORDER_PATH_MAX];
	int placeholder_count = 0;
	for (long long offset = -1; offset <= 8; offset++) {
		for (unsigned suffix = 0; suffix < 6; suffix++) {
			char path[MASTER_MIX_RECORDER_PATH_MAX];
			if (!master_mix_recorder_build_path(
				    ".", (time_t)((long long)now + offset),
				    suffix, path, sizeof(path)))
				continue;
			FILE *file = fopen(path, "wb");
			if (!file)
				continue;
			(void)fwrite("keep", 1, 4, file);
			fclose(file);
			snprintf(placeholders[placeholder_count],
				 sizeof(placeholders[0]), "%s", path);
			placeholder_count++;
		}
	}
	CHECK(placeholder_count > 0);

	enum master_mix_recorder_error error = MASTER_MIX_RECORDER_ERROR_NONE;
	char path[MASTER_MIX_RECORDER_PATH_MAX];
	struct master_mix_recorder *recorder = master_mix_recorder_start(
		".", 48000, 2, MASTER_MIX_WAV_FLOAT32, &error, path,
		sizeof(path));
	CHECK(recorder != NULL);
	if (recorder) {
		CHECK(strstr(path, "-6.wav") != NULL);
		for (int i = 0; i < placeholder_count; i++)
			CHECK(strcmp(path, placeholders[i]) != 0);
		master_mix_recorder_stop(recorder);
		CHECK(!master_mix_recorder_failed(recorder, &error));
		master_mix_recorder_destroy(recorder);
		remove(path);
	}

	for (int i = 0; i < placeholder_count; i++) {
		size_t length = 0;
		unsigned char *data =
			read_file(placeholders[i], &length);
		CHECK(data != NULL);
		if (data) {
			CHECK(length == 4 && memcmp(data, "keep", 4) == 0);
			free(data);
		}
		remove(placeholders[i]);
	}
}

#ifndef _WIN32
static void test_writer_thread_write_failure(void)
{
	struct rlimit old_limit;
	if (getrlimit(RLIMIT_FSIZE, &old_limit) != 0)
		return;
	if (old_limit.rlim_cur != RLIM_INFINITY &&
	    old_limit.rlim_cur <= 1024)
		return;

	enum master_mix_recorder_error error = MASTER_MIX_RECORDER_ERROR_NONE;
	char path[MASTER_MIX_RECORDER_PATH_MAX];
	struct master_mix_recorder *recorder = master_mix_recorder_start(
		".", 48000, 2, MASTER_MIX_WAV_FLOAT32, &error, path,
		sizeof(path));
	CHECK(recorder != NULL);
	if (!recorder)
		return;

	/* Lower the file size limit to 1024 bytes, so the next data write in
	 * the writer thread fails like a full disk (EFBIG instead of SIGXFSZ
	 * because the signal is ignored). The header was flushed at open. */
	struct rlimit limit = old_limit;
	limit.rlim_cur = 1024;
	void (*old_handler)(int) = signal(SIGXFSZ, SIG_IGN);
	CHECK(setrlimit(RLIMIT_FSIZE, &limit) == 0);

	float left[1024];
	float right[1024];
	for (size_t i = 0; i < 1024; i++) {
		left[i] = 0.5f;
		right[i] = -0.5f;
	}
	const float *planes[2] = {left, right};
	master_mix_recorder_push(recorder, planes, 1024);

	bool failed = false;
	for (int i = 0; i < 400 && !failed; i++) {
		failed = master_mix_recorder_failed(recorder, &error);
		if (!failed)
			test_sleep_ms(5);
	}

	/* Restore the process limit before any other file I/O. */
	(void)setrlimit(RLIMIT_FSIZE, &old_limit);
	(void)signal(SIGXFSZ, old_handler);

	CHECK(failed);
	CHECK(error == MASTER_MIX_RECORDER_ERROR_WRITE_FAILED);
	master_mix_recorder_stop(recorder);
	CHECK(master_mix_recorder_failed(recorder, &error));
	CHECK(error == MASTER_MIX_RECORDER_ERROR_WRITE_FAILED);
	master_mix_recorder_destroy(recorder);

	size_t length = 0;
	unsigned char *data = read_file(path, &length);
	CHECK(data != NULL);
	if (data) {
		CHECK(length >= 56);
		if (length >= 56) {
			CHECK(memcmp(data, "RIFF", 4) == 0);
			CHECK(memcmp(data + 8, "WAVE", 4) == 0);
			const uint32_t data_bytes = rd_u32(data + 52);
			CHECK((uint64_t)data_bytes <=
			      (uint64_t)length - 56);
		}
		free(data);
	}
	remove(path);
}
#endif

int main(void)
{
	test_build_path();
	test_partial_blocks();
	test_multiple_blocks();
	test_ring_wraparound();
	test_auto_split();
	test_exclusive_file_names();
#ifndef _WIN32
	test_writer_thread_write_failure();
#endif

	if (g_failures) {
		fprintf(stderr, "%d of %d checks failed\n", g_failures,
			g_checks);
		return 1;
	}
	printf("recorder: %d checks passed\n", g_checks);
	return 0;
}
