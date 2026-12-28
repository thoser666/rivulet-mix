/*
 * Unit tests for the WAV writer (src/master-mix-wav.c)
 *
 * Writes real temporary files (in the current directory, removed afterwards)
 * and checks headers, sizes and sample formats. No OBS dependency.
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

#include "master-mix-wav.h"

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

static uint16_t rd_u16(const unsigned char *p)
{
	return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd_u32(const unsigned char *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
	       ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int32_t rd_i16(const unsigned char *p)
{
	return (int16_t)rd_u16(p);
}

static int32_t rd_i24(const unsigned char *p)
{
	uint32_t value = (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
			 ((uint32_t)p[2] << 16);
	if (value & 0x800000u)
		value |= 0xFF000000u;
	return (int32_t)value;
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

static void check_riff(const unsigned char *data, size_t length,
		       uint16_t format_tag, uint16_t channels, uint32_t rate,
		       uint16_t bits, uint32_t data_bytes)
{
	const size_t header_size = format_tag == 3 ? 56 : 44;
	CHECK(length >= header_size);
	CHECK(memcmp(data, "RIFF", 4) == 0);
	CHECK(rd_u32(data + 4) == (uint32_t)(header_size - 8 + data_bytes));
	CHECK(memcmp(data + 8, "WAVE", 4) == 0);
	CHECK(memcmp(data + 12, "fmt ", 4) == 0);
	CHECK(rd_u32(data + 16) == 16);
	CHECK(rd_u16(data + 20) == format_tag);
	CHECK(rd_u16(data + 22) == channels);
	CHECK(rd_u32(data + 24) == rate);
	const uint32_t block_align = (uint32_t)channels * (bits / 8);
	CHECK(rd_u32(data + 28) == rate * block_align);
	CHECK(rd_u16(data + 32) == (uint16_t)block_align);
	CHECK(rd_u16(data + 34) == bits);
	if (format_tag == 3) {
		CHECK(memcmp(data + 36, "fact", 4) == 0);
		CHECK(rd_u32(data + 40) == 4);
		CHECK(memcmp(data + 48, "data", 4) == 0);
		CHECK(rd_u32(data + 52) == data_bytes);
	} else {
		CHECK(memcmp(data + 36, "data", 4) == 0);
		CHECK(rd_u32(data + 40) == data_bytes);
	}
}

static void test_float32_short_and_long_blocks(void)
{
	const char *path = "test_master_mix_wav_float.wav";
	remove(path);

	struct master_mix_wav wav;
	CHECK(master_mix_wav_open(&wav, path, 48000, 2,
				  MASTER_MIX_WAV_FLOAT32) ==
	      MASTER_MIX_WAV_OPEN_OK);
	CHECK(wav.file != NULL);
	CHECK(!wav.failed);

	/* One frame, a tiny block, and a long block crossing the internal
	 * 1024-frame chunk. 1 + 3 + 2048 = 2052 frames. */
	const float one[2] = {0.25f, -0.75f};
	CHECK(master_mix_wav_write(&wav, one, 1));
	const float three[6] = {0.5f, -0.5f, 0.125f, -0.125f, 1.0f, -1.0f};
	CHECK(master_mix_wav_write(&wav, three, 3));
	const size_t long_frames = 2048;
	float *big = malloc(long_frames * 2 * sizeof(float));
	CHECK(big != NULL);
	if (big) {
		for (size_t i = 0; i < long_frames * 2; i++)
			big[i] = (float)((int)(i % 200) - 100) / 200.0f;
		CHECK(master_mix_wav_write(&wav, big, long_frames));
	}
	CHECK(master_mix_wav_write(&wav, one, 0));
	CHECK(master_mix_wav_finalize(&wav));
	CHECK(wav.file == NULL);
	CHECK(!wav.failed);
	CHECK(wav.frames == 2052);
	CHECK(wav.data_bytes == 2052u * 2u * 4u);

	size_t length = 0;
	unsigned char *data = read_file(path, &length);
	CHECK(data != NULL);
	if (data) {
		const uint32_t data_bytes = 2052u * 2u * 4u;
		check_riff(data, length, 3, 2, 48000, 32, data_bytes);
		CHECK(length == 56 + data_bytes);
		CHECK(rd_u32(data + 44) == 2052);
		CHECK_NEAR(rd_f32(data + 56), 0.25, 1e-7);
		CHECK_NEAR(rd_f32(data + 60), -0.75, 1e-7);
		CHECK_NEAR(rd_f32(data + 56 + 4 * 4), 0.125, 1e-7);
		const size_t last = 56 + (size_t)data_bytes - 8;
		if (big) {
			CHECK_NEAR(rd_f32(data + last), big[(long_frames * 2) - 2],
				   1e-7);
			CHECK_NEAR(rd_f32(data + last + 4),
				   big[(long_frames * 2) - 1], 1e-7);
		}
		free(data);
	}
	free(big);
	remove(path);
}

static void test_refresh_header_keeps_file_valid(void)
{
	const char *path = "test_master_mix_wav_refresh.wav";
	remove(path);

	struct master_mix_wav wav;
	CHECK(master_mix_wav_open(&wav, path, 44100, 1,
				  MASTER_MIX_WAV_FLOAT32) ==
	      MASTER_MIX_WAV_OPEN_OK);
	const size_t first_frames = 100;
	float block[100];
	for (size_t i = 0; i < first_frames; i++)
		block[i] = (float)i / 100.0f;
	CHECK(master_mix_wav_write(&wav, block, first_frames));

	/* Header refresh while still recording: the file on disk is a valid
	 * WAV that describes the data written so far. */
	CHECK(master_mix_wav_refresh_header(&wav));
	size_t length = 0;
	unsigned char *data = read_file(path, &length);
	CHECK(data != NULL);
	if (data) {
		check_riff(data, length, 3, 1, 44100, 32,
			   (uint32_t)(first_frames * 4));
		CHECK(length == 56 + first_frames * 4);
		CHECK(rd_u32(data + 44) == (uint32_t)first_frames);
		CHECK_NEAR(rd_f32(data + 56 + 99 * 4), 0.99f, 1e-6);
		free(data);
	}

	/* More data, then the normal finalize updates the sizes again. */
	float tail[50];
	for (size_t i = 0; i < 50; i++)
		tail[i] = 0.5f;
	CHECK(master_mix_wav_write(&wav, tail, 50));
	CHECK(master_mix_wav_finalize(&wav));

	data = read_file(path, &length);
	CHECK(data != NULL);
	if (data) {
		check_riff(data, length, 3, 1, 44100, 32, 150u * 4u);
		CHECK(length == 56 + 150 * 4);
		CHECK(rd_u32(data + 44) == 150);
		CHECK_NEAR(rd_f32(data + 56 + 149 * 4), 0.5f, 1e-6);
		free(data);
	}
	remove(path);
}

static void test_pcm16_format_and_clamping(void)
{
	const char *path = "test_master_mix_wav_pcm16.wav";
	remove(path);

	struct master_mix_wav wav;
	CHECK(master_mix_wav_open(&wav, path, 48000, 2,
				  MASTER_MIX_WAV_PCM16) ==
	      MASTER_MIX_WAV_OPEN_OK);
	const float frames[8] = {0.5f,  -0.5f, 1.0f,  -1.0f,
				 1.5f,  -1.5f, NAN,   -0.25f};
	CHECK(master_mix_wav_write(&wav, frames, 4));
	CHECK(master_mix_wav_finalize(&wav));

	size_t length = 0;
	unsigned char *data = read_file(path, &length);
	CHECK(data != NULL);
	if (data) {
		check_riff(data, length, 1, 2, 48000, 16, 16);
		CHECK(length == 44 + 16);
		CHECK(rd_i16(data + 44) == 16384);
		CHECK(rd_i16(data + 46) == -16384);
		CHECK(rd_i16(data + 48) == 32767);
		CHECK(rd_i16(data + 50) == -32767);
		CHECK(rd_i16(data + 52) == 32767);
		CHECK(rd_i16(data + 54) == -32767);
		CHECK(rd_i16(data + 56) == 0);
		CHECK(rd_i16(data + 58) == -8192);
		free(data);
	}
	remove(path);
}

static void test_pcm24_format_and_long_block(void)
{
	const char *path = "test_master_mix_wav_pcm24.wav";
	remove(path);

	struct master_mix_wav wav;
	CHECK(master_mix_wav_open(&wav, path, 96000, 2,
				  MASTER_MIX_WAV_PCM24) ==
	      MASTER_MIX_WAV_OPEN_OK);
	const float frames[6] = {0.5f, -0.5f, 1.0f, -1.0f, -0.25f, 0.0f};
	CHECK(master_mix_wav_write(&wav, frames, 3));

	const size_t long_frames = 1500;
	float *big = malloc(long_frames * 2 * sizeof(float));
	CHECK(big != NULL);
	if (big) {
		for (size_t i = 0; i < long_frames * 2; i++)
			big[i] = 0.25f;
		CHECK(master_mix_wav_write(&wav, big, long_frames));
	}
	CHECK(master_mix_wav_finalize(&wav));

	const uint32_t total_frames = 1503;
	const uint32_t data_bytes = total_frames * 2u * 3u;
	size_t length = 0;
	unsigned char *data = read_file(path, &length);
	CHECK(data != NULL);
	if (data) {
		check_riff(data, length, 1, 2, 96000, 24, data_bytes);
		CHECK(length == 44 + data_bytes);
		CHECK(rd_i24(data + 44) == 4194304);
		CHECK(rd_i24(data + 47) == -4194304);
		CHECK(rd_i24(data + 50) == 8388607);
		CHECK(rd_i24(data + 53) == -8388607);
		CHECK(rd_i24(data + 56) == -2097152);
		CHECK(rd_i24(data + 59) == 0);
		const size_t last = 44 + (size_t)data_bytes - 6;
		CHECK(rd_i24(data + last) == 2097152);
		free(data);
	}
	free(big);
	remove(path);
}

static void test_open_and_argument_failures(void)
{
	struct master_mix_wav wav;
	const float frame[2] = {0.1f, 0.2f};
	const char *path = "test_master_mix_wav_bad.wav";
	remove(path);

	CHECK(master_mix_wav_open(NULL, path, 48000, 2,
				 MASTER_MIX_WAV_FLOAT32) ==
	      MASTER_MIX_WAV_OPEN_ERROR);
	CHECK(master_mix_wav_open(&wav, NULL, 48000, 2,
				 MASTER_MIX_WAV_FLOAT32) ==
	      MASTER_MIX_WAV_OPEN_ERROR);
	CHECK(wav.failed && wav.file == NULL);
	CHECK(master_mix_wav_open(&wav, "", 48000, 2,
				 MASTER_MIX_WAV_FLOAT32) ==
	      MASTER_MIX_WAV_OPEN_ERROR);
	CHECK(master_mix_wav_open(&wav, path, 0, 2,
				 MASTER_MIX_WAV_FLOAT32) ==
	      MASTER_MIX_WAV_OPEN_ERROR);
	CHECK(master_mix_wav_open(&wav, path, 48000, 0,
				 MASTER_MIX_WAV_FLOAT32) ==
	      MASTER_MIX_WAV_OPEN_ERROR);
	CHECK(master_mix_wav_open(&wav, path, 48000,
				 MASTER_MIX_WAV_MAX_CHANNELS + 1,
				 MASTER_MIX_WAV_FLOAT32) ==
	      MASTER_MIX_WAV_OPEN_ERROR);
	CHECK(master_mix_wav_open(&wav, path, 48000, 2,
				 (enum master_mix_wav_format)99) ==
	      MASTER_MIX_WAV_OPEN_ERROR);
	CHECK(master_mix_wav_open(&wav, "missing-wav-dir-xyz/out.wav",
				 48000, 2, MASTER_MIX_WAV_FLOAT32) ==
	      MASTER_MIX_WAV_OPEN_ERROR);
	CHECK(!wav.file);
	CHECK(master_mix_wav_open(&wav, path, 500000, 2,
				 MASTER_MIX_WAV_FLOAT32) ==
	      MASTER_MIX_WAV_OPEN_ERROR);

	CHECK(!master_mix_wav_write(NULL, frame, 1));
	CHECK(!master_mix_wav_refresh_header(NULL));
	CHECK(!master_mix_wav_finalize(NULL));
	CHECK(!master_mix_wav_write(&wav, frame, 1));

	/* A valid writer stops accepting data after finalize. */
	CHECK(master_mix_wav_open(&wav, path, 48000, 2,
				  MASTER_MIX_WAV_FLOAT32) ==
	      MASTER_MIX_WAV_OPEN_OK);
	CHECK(master_mix_wav_write(&wav, frame, 1));
	CHECK(master_mix_wav_finalize(&wav));
	CHECK(!master_mix_wav_write(&wav, frame, 1));
	CHECK(wav.failed);
	CHECK(!master_mix_wav_refresh_header(&wav));
	CHECK(!master_mix_wav_finalize(&wav));
	remove(path);
}

static void test_open_is_exclusive(void)
{
	const char *path = "test_master_mix_wav_exclusive.wav";
	remove(path);

	struct master_mix_wav wav;
	CHECK(master_mix_wav_open(&wav, path, 48000, 2,
				  MASTER_MIX_WAV_FLOAT32) ==
	      MASTER_MIX_WAV_OPEN_OK);
	const float frames[2] = {0.25f, -0.25f};
	CHECK(master_mix_wav_write(&wav, frames, 1));

	/* A second open of the same path must report the existing file and
	 * leave it untouched - no truncation while the first writer runs. */
	struct master_mix_wav second;
	CHECK(master_mix_wav_open(&second, path, 48000, 2,
				  MASTER_MIX_WAV_PCM16) ==
	      MASTER_MIX_WAV_OPEN_EXISTS);
	CHECK(second.file == NULL);
	CHECK(second.failed);

	CHECK(master_mix_wav_finalize(&wav));
	size_t length = 0;
	unsigned char *data = read_file(path, &length);
	CHECK(data != NULL);
	if (data) {
		check_riff(data, length, 3, 2, 48000, 32, 8);
		CHECK(length == 56 + 8);
		CHECK_NEAR(rd_f32(data + 56), 0.25, 1e-7);
		free(data);
	}

	/* An existing non-WAV file is reported, never overwritten. */
	remove(path);
	FILE *existing = fopen(path, "wb");
	CHECK(existing != NULL);
	if (existing) {
		CHECK(fwrite("keep", 1, 4, existing) == 4);
		fclose(existing);
	}
	CHECK(master_mix_wav_open(&wav, path, 48000, 2,
				  MASTER_MIX_WAV_FLOAT32) ==
	      MASTER_MIX_WAV_OPEN_EXISTS);
	length = 0;
	data = read_file(path, &length);
	CHECK(data != NULL);
	if (data) {
		CHECK(length == 4 && memcmp(data, "keep", 4) == 0);
		free(data);
	}
	remove(path);
}

static void test_riff_size_limit(void)
{
	const char *path = "test_master_mix_wav_limit.wav";
	remove(path);

	struct master_mix_wav wav;
	CHECK(master_mix_wav_open(&wav, path, 48000, 2,
				  MASTER_MIX_WAV_FLOAT32) ==
	      MASTER_MIX_WAV_OPEN_OK);
	const float frame[2] = {0.25f, -0.25f};
	CHECK(master_mix_wav_write(&wav, frame, 1));

	/* Move the bookkeeping to one frame below the RIFF limit: that frame
	 * still fits, the next one is refused as a size-limit stop, not as a
	 * write error. */
	const uint64_t max_data = 0xFFFFFFFFULL - (56 - 8);
	wav.data_bytes = max_data - 8;
	wav.frames = 1000;
	CHECK(master_mix_wav_write(&wav, frame, 1));
	CHECK(!wav.limit_reached);
	CHECK(wav.data_bytes == max_data);
	CHECK(!master_mix_wav_write(&wav, frame, 1));
	CHECK(wav.failed);
	CHECK(wav.limit_reached);
	CHECK(wav.data_bytes == max_data);
	CHECK(!master_mix_wav_refresh_header(&wav));
	CHECK(!master_mix_wav_finalize(&wav));
	remove(path);
}

static void test_write_failure_is_safe(void)
{
	const char *path = "test_master_mix_wav_fail.wav";
	remove(path);

	struct master_mix_wav wav;
	CHECK(master_mix_wav_open(&wav, path, 48000, 2,
				  MASTER_MIX_WAV_FLOAT32) ==
	      MASTER_MIX_WAV_OPEN_OK);
	const float frames[4] = {0.25f, -0.25f, 0.5f, -0.5f};
	CHECK(master_mix_wav_write(&wav, frames, 2));

	/* Simulate a stream that disappeared (removed drive): close the
	 * underlying file so the next write fails instead of crashing. */
	fclose(wav.file);
	wav.file = NULL;
	CHECK(!master_mix_wav_write(&wav, frames, 1));
	CHECK(wav.failed);
	CHECK(!master_mix_wav_refresh_header(&wav));
	/* Finalize after a failure is safe and reports the failure. */
	CHECK(!master_mix_wav_finalize(&wav));
	CHECK(wav.file == NULL);
	CHECK(!wav.limit_reached);

	/* Make the real fwrite fail like a full disk: reopen the same file
	 * read-only as the writer's stream. This needs no special device and
	 * cannot remove one, even when the tests run as root. */
	remove(path);
	CHECK(master_mix_wav_open(&wav, path, 48000, 2,
				  MASTER_MIX_WAV_FLOAT32) ==
	      MASTER_MIX_WAV_OPEN_OK);
	if (wav.file) {
		fclose(wav.file);
		wav.file = fopen(path, "rb");
		CHECK(wav.file != NULL);
	}
	CHECK(!master_mix_wav_write(&wav, frames, 2));
	CHECK(wav.failed);
	CHECK(!master_mix_wav_refresh_header(&wav));
	CHECK(!master_mix_wav_finalize(&wav));
	CHECK(wav.file == NULL);
	remove(path);
}

int main(void)
{
	test_float32_short_and_long_blocks();
	test_refresh_header_keeps_file_valid();
	test_pcm16_format_and_clamping();
	test_pcm24_format_and_long_block();
	test_open_and_argument_failures();
	test_open_is_exclusive();
	test_riff_size_limit();
	test_write_failure_is_safe();

	if (g_failures) {
		fprintf(stderr, "%d of %d checks failed\n", g_failures,
			g_checks);
		return 1;
	}
	printf("wav: %d checks passed\n", g_checks);
	return 0;
}
