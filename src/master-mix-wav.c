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

#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "master-mix-wav.h"

#define WAV_CHUNK_FRAMES 1024
#define WAV_HEADER_PCM_SIZE 44
#define WAV_HEADER_FLOAT_SIZE 56
#define WAV_RIFF_LIMIT 0xFFFFFFFFULL

static bool wav_format_valid(enum master_mix_wav_format format)
{
	return format == MASTER_MIX_WAV_FLOAT32 ||
	       format == MASTER_MIX_WAV_PCM24 ||
	       format == MASTER_MIX_WAV_PCM16;
}

static unsigned wav_bits(enum master_mix_wav_format format)
{
	switch (format) {
	case MASTER_MIX_WAV_FLOAT32:
		return 32;
	case MASTER_MIX_WAV_PCM24:
		return 24;
	case MASTER_MIX_WAV_PCM16:
	default:
		return 16;
	}
}

static unsigned wav_bytes_per_sample(enum master_mix_wav_format format)
{
	return wav_bits(format) / 8;
}

static size_t wav_header_size(enum master_mix_wav_format format)
{
	return format == MASTER_MIX_WAV_FLOAT32 ? WAV_HEADER_FLOAT_SIZE
						 : WAV_HEADER_PCM_SIZE;
}

static int wav_seek(FILE *file, int64_t offset, int whence)
{
#if defined(_WIN32)
	return _fseeki64(file, offset, whence);
#else
	return fseeko(file, (off_t)offset, whence);
#endif
}

#if defined(_WIN32)
/* Paths cross the recorder, the dock and the settings as UTF-8 strings, so
 * the Win32/CRT calls have to see UTF-16 to handle umlauts and other
 * characters outside the ANSI code page. */
static wchar_t *wav_utf8_to_wide(const char *path)
{
	if (!path)
		return NULL;
	const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
					       path, -1, NULL, 0);
	if (length <= 0)
		return NULL;
	wchar_t *wide = malloc((size_t)length * sizeof(wchar_t));
	if (!wide)
		return NULL;
	if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1,
				wide, length) <= 0) {
		free(wide);
		return NULL;
	}
	return wide;
}
#endif

static void wav_remove(const char *path)
{
#if defined(_WIN32)
	wchar_t *wide = wav_utf8_to_wide(path);
	if (wide) {
		_wremove(wide);
		free(wide);
	}
#else
	remove(path);
#endif
}

/* Creates @p path only if it does not exist yet (no truncation of an existing
 * file, no race between a check and the open). */
static enum master_mix_wav_open_result wav_create_file(const char *path,
						       FILE **out_file)
{
	*out_file = NULL;
#if defined(_WIN32)
	wchar_t *wide = wav_utf8_to_wide(path);
	if (!wide)
		return MASTER_MIX_WAV_OPEN_ERROR;
	const int fd = _wopen(wide,
			      _O_WRONLY | _O_CREAT | _O_EXCL | _O_BINARY,
			      _S_IREAD | _S_IWRITE);
	const int saved_errno = errno;
	if (fd < 0) {
		free(wide);
		return saved_errno == EEXIST ? MASTER_MIX_WAV_OPEN_EXISTS
					     : MASTER_MIX_WAV_OPEN_ERROR;
	}
	FILE *file = _fdopen(fd, "wb");
	if (!file) {
		_close(fd);
		_wremove(wide);
		free(wide);
		return MASTER_MIX_WAV_OPEN_ERROR;
	}
	free(wide);
	*out_file = file;
	return MASTER_MIX_WAV_OPEN_OK;
#else
	const int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC,
			    0666);
	if (fd < 0)
		return errno == EEXIST ? MASTER_MIX_WAV_OPEN_EXISTS
				       : MASTER_MIX_WAV_OPEN_ERROR;
	FILE *file = fdopen(fd, "wb");
	if (!file) {
		close(fd);
		remove(path);
		return MASTER_MIX_WAV_OPEN_ERROR;
	}
	*out_file = file;
	return MASTER_MIX_WAV_OPEN_OK;
#endif
}

static void put_u16(unsigned char *dst, uint16_t value)
{
	dst[0] = (unsigned char)(value & 0xFFu);
	dst[1] = (unsigned char)((value >> 8) & 0xFFu);
}

static void put_u32(unsigned char *dst, uint32_t value)
{
	dst[0] = (unsigned char)(value & 0xFFu);
	dst[1] = (unsigned char)((value >> 8) & 0xFFu);
	dst[2] = (unsigned char)((value >> 16) & 0xFFu);
	dst[3] = (unsigned char)((value >> 24) & 0xFFu);
}

static void wav_build_header(const struct master_mix_wav *wav,
			     uint64_t data_bytes, uint64_t frames,
			     unsigned char *header, size_t *header_len)
{
	const bool is_float = wav->format == MASTER_MIX_WAV_FLOAT32;
	const unsigned bits = wav_bits(wav->format);
	const unsigned channels = wav->channels;
	const unsigned block_align = channels * (bits / 8);
	const uint32_t byte_rate = wav->sample_rate * block_align;
	const size_t total = wav_header_size(wav->format);
	const uint64_t riff_size = (uint64_t)(total - 8) + data_bytes;
	size_t pos = 0;

	memcpy(header + pos, "RIFF", 4);
	pos += 4;
	put_u32(header + pos, (uint32_t)riff_size);
	pos += 4;
	memcpy(header + pos, "WAVE", 4);
	pos += 4;

	memcpy(header + pos, "fmt ", 4);
	pos += 4;
	put_u32(header + pos, 16);
	pos += 4;
	put_u16(header + pos, is_float ? 3u : 1u);
	pos += 2;
	put_u16(header + pos, (uint16_t)channels);
	pos += 2;
	put_u32(header + pos, wav->sample_rate);
	pos += 4;
	put_u32(header + pos, byte_rate);
	pos += 4;
	put_u16(header + pos, (uint16_t)block_align);
	pos += 2;
	put_u16(header + pos, (uint16_t)bits);
	pos += 2;

	if (is_float) {
		/* IEEE float files should carry a fact chunk; some decoders
		 * rely on it to accept format tag 3. */
		memcpy(header + pos, "fact", 4);
		pos += 4;
		put_u32(header + pos, 4);
		pos += 4;
		put_u32(header + pos,
			(uint32_t)(frames > 0xFFFFFFFFULL ? 0xFFFFFFFFULL
							  : frames));
		pos += 4;
	}

	memcpy(header + pos, "data", 4);
	pos += 4;
	put_u32(header + pos, (uint32_t)data_bytes);
	pos += 4;

	*header_len = pos;
}

/* Writes the header at offset 0 and seeks back to the end of the file. */
static bool wav_write_header(struct master_mix_wav *wav, uint64_t data_bytes,
			     uint64_t frames)
{
	unsigned char header[WAV_HEADER_FLOAT_SIZE];
	size_t header_len = 0;

	wav_build_header(wav, data_bytes, frames, header, &header_len);
	if (wav_seek(wav->file, 0, SEEK_SET) != 0)
		return false;
	if (fwrite(header, 1, header_len, wav->file) != header_len)
		return false;
	if (wav_seek(wav->file, 0, SEEK_END) != 0)
		return false;
	return true;
}

enum master_mix_wav_open_result master_mix_wav_open(
	struct master_mix_wav *wav, const char *path, uint32_t sample_rate,
	unsigned channels, enum master_mix_wav_format format)
{
	if (!wav)
		return MASTER_MIX_WAV_OPEN_ERROR;
	memset(wav, 0, sizeof(*wav));
	wav->sample_rate = sample_rate;
	wav->channels = channels;
	wav->format = format;

	if (!path || !*path || sample_rate == 0 || sample_rate > 384000 ||
	    channels == 0 || channels > MASTER_MIX_WAV_MAX_CHANNELS ||
	    !wav_format_valid(format)) {
		wav->failed = true;
		return MASTER_MIX_WAV_OPEN_ERROR;
	}

	const enum master_mix_wav_open_result result =
		wav_create_file(path, &wav->file);
	if (result != MASTER_MIX_WAV_OPEN_OK) {
		wav->failed = true;
		return result;
	}
	if (!wav_write_header(wav, 0, 0) || fflush(wav->file) != 0) {
		fclose(wav->file);
		wav->file = NULL;
		wav_remove(path);
		wav->failed = true;
		return MASTER_MIX_WAV_OPEN_ERROR;
	}
	return MASTER_MIX_WAV_OPEN_OK;
}

static void wav_convert(const struct master_mix_wav *wav,
			const float *interleaved, size_t frames,
			unsigned char *out)
{
	const unsigned channels = wav->channels;
	const size_t count = frames * channels;

	if (wav->format == MASTER_MIX_WAV_FLOAT32) {
		for (size_t i = 0; i < count; i++) {
			float value = interleaved[i];
			if (value != value)
				value = 0.0f;
			memcpy(out + i * 4, &value, sizeof(value));
		}
		return;
	}

	const float scale = wav->format == MASTER_MIX_WAV_PCM24 ? 8388607.0f
								: 32767.0f;
	unsigned char *dst = out;
	for (size_t i = 0; i < count; i++) {
		float value = interleaved[i];
		if (value != value)
			value = 0.0f;
		if (value > 1.0f)
			value = 1.0f;
		if (value < -1.0f)
			value = -1.0f;
		const float scaled = value * scale;
		const int32_t sample = (int32_t)(scaled >= 0.0f
							 ? scaled + 0.5f
							 : scaled - 0.5f);
		if (wav->format == MASTER_MIX_WAV_PCM24) {
			const uint32_t bits = (uint32_t)sample & 0xFFFFFFu;
			dst[0] = (unsigned char)(bits & 0xFFu);
			dst[1] = (unsigned char)((bits >> 8) & 0xFFu);
			dst[2] = (unsigned char)((bits >> 16) & 0xFFu);
			dst += 3;
		} else {
			const uint16_t bits = (uint16_t)((uint32_t)sample &
							 0xFFFFu);
			dst[0] = (unsigned char)(bits & 0xFFu);
			dst[1] = (unsigned char)((bits >> 8) & 0xFFu);
			dst += 2;
		}
	}
}

bool master_mix_wav_write(struct master_mix_wav *wav, const float *interleaved,
			  size_t frames)
{
	if (!wav || !interleaved)
		return false;
	if (wav->failed || wav->finalized || !wav->file) {
		wav->failed = true;
		return false;
	}
	if (frames == 0)
		return true;

	const unsigned bytes_per_sample = wav_bytes_per_sample(wav->format);
	const uint64_t bytes_per_frame = (uint64_t)wav->channels *
					 bytes_per_sample;
	const uint64_t header_size = wav_header_size(wav->format);
	const uint64_t riff_max = WAV_RIFF_LIMIT - (header_size - 8);
	const uint64_t max_data =
		(wav->max_data_bytes > 0 && wav->max_data_bytes < riff_max)
			? wav->max_data_bytes
			: riff_max;
	/* The WAV header stores 32-bit byte counts. Stop cleanly before the
	 * file would exceed that instead of writing bytes the header cannot
	 * describe. */
	if (bytes_per_frame == 0) {
		wav->failed = true;
		return false;
	}
	const uint64_t remaining =
		wav->data_bytes < max_data ? max_data - wav->data_bytes : 0;
	if ((uint64_t)frames > remaining / bytes_per_frame) {
		wav->limit_reached = true;
		wav->failed = true;
		return false;
	}

	unsigned char chunk[WAV_CHUNK_FRAMES * MASTER_MIX_WAV_MAX_CHANNELS * 4];
	size_t done = 0;
	while (done < frames) {
		size_t block = frames - done;
		if (block > WAV_CHUNK_FRAMES)
			block = WAV_CHUNK_FRAMES;
		wav_convert(wav, interleaved + done * wav->channels, block,
			    chunk);
		const size_t bytes = block * (size_t)bytes_per_frame;
		if (fwrite(chunk, 1, bytes, wav->file) != bytes) {
			wav->failed = true;
			return false;
		}
		done += block;
		wav->data_bytes += bytes;
		wav->frames += block;
	}
	return true;
}

bool master_mix_wav_refresh_header(struct master_mix_wav *wav)
{
	if (!wav || !wav->file || wav->failed)
		return false;
	if (fflush(wav->file) != 0) {
		wav->failed = true;
		return false;
	}
	if (!wav_write_header(wav, wav->data_bytes, wav->frames) ||
	    fflush(wav->file) != 0) {
		wav->failed = true;
		return false;
	}
	return true;
}

bool master_mix_wav_finalize(struct master_mix_wav *wav)
{
	if (!wav)
		return false;

	bool ok = !wav->failed;
	if (wav->file) {
		if (ok) {
			if (fflush(wav->file) != 0)
				ok = false;
			if (ok && !wav_write_header(wav, wav->data_bytes,
						    wav->frames))
				ok = false;
			if (ok && fflush(wav->file) != 0)
				ok = false;
		} else {
			/* Best effort after a failed write (disk full, removed
			 * drive): keep the sizes of what did reach the file. */
			(void)fflush(wav->file);
			(void)wav_write_header(wav, wav->data_bytes,
					       wav->frames);
			(void)fflush(wav->file);
		}
		if (fclose(wav->file) != 0)
			ok = false;
		wav->file = NULL;
	}
	if (!ok)
		wav->failed = true;
	wav->finalized = true;
	return ok;
}
