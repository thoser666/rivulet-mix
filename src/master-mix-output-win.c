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
 * with this program. If not, see <https://www.gnu.org/licenses/>
 */

/*
 * Windows (WASAPI) device output for the master bus. Adopted from
 * exeldro/obs-audio-monitor (audio-monitor-win.c, GPL-2.0), trimmed to
 * our needs:
 *  - no VBAN streaming, no mono/balance processing (gain is applied by
 *    the core before audio reaches this sink),
 *  - added an overflow guard: when the device buffer is nearly full we
 *    drop the block instead of tearing the device down.
 *
 * The device is opened when the output object is created - on the UI thread
 * that selects it, never on the OBS audio thread: CoCreateInstance,
 * Activate and Initialize can take hundreds of milliseconds (driver, APO,
 * exclusive-mode arbitration) and would stall the whole mix. The audio
 * thread only writes: push mode, 100 ms shared-mode buffer, blocks every
 * ~21 ms, and a bounded wait for the lock instead of a blocking one.
 */

#include "master-mix-output.h"

#include <obs-module.h>
#include <media-io/audio-resampler.h>
#include <util/platform.h>
#include <util/threading.h>

#include <audioclient.h>
#include <mmdeviceapi.h>
#include <windows.h>

#include <string.h>

#ifndef KSAUDIO_SPEAKER_2POINT1
#define KSAUDIO_SPEAKER_2POINT1 (KSAUDIO_SPEAKER_STEREO | SPEAKER_LOW_FREQUENCY)
#endif

#ifndef KSAUDIO_SPEAKER_4POINT1
#define KSAUDIO_SPEAKER_4POINT1 (KSAUDIO_SPEAKER_SURROUND | SPEAKER_LOW_FREQUENCY)
#endif

#define KSAUDIO_SPEAKER_SURROUND_AVUTIL \
	(KSAUDIO_SPEAKER_STEREO | SPEAKER_FRONT_CENTER)

#define safe_release(ptr)            \
	do {                         \
		if (ptr) {           \
			(ptr)->lpVtbl->Release(ptr); \
			(ptr) = NULL; \
		}                    \
	} while (false)

#define do_log(level, format, ...) \
	blog(level, "[Master Audio Mix] " format, ##__VA_ARGS__)

/* CLSID/IIDs, defined with DECLSPEC_SELECTANY so they are usable on both
 * MSVC (headers only declare them) and MinGW (headers already declare
 * them too) without duplicate-definition errors. Same pattern as the
 * reference implementation. */
#define ACTUALLY_DEFINE_GUID(name, l, w1, w2, b1, b2, b3, b4, b5, b6, b7, b8) \
	EXTERN_C const GUID DECLSPEC_SELECTANY name = {                       \
		l, w1, w2, {b1, b2, b3, b4, b5, b6, b7, b8}}

ACTUALLY_DEFINE_GUID(CLSID_MMDeviceEnumerator, 0xBCDE0395, 0xE52F, 0x467C,
		     0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E);
ACTUALLY_DEFINE_GUID(IID_IMMDeviceEnumerator, 0xA95664D2, 0x9614, 0x4F35,
		     0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6);
ACTUALLY_DEFINE_GUID(IID_IAudioClient, 0x1CB9AD4C, 0xDBFA, 0x4C32,
		     0xB1, 0x78, 0xC2, 0xF5, 0x68, 0xA7, 0x03, 0xB2);
ACTUALLY_DEFINE_GUID(IID_IAudioRenderClient, 0xF294ACFC, 0x3146, 0x4483,
		     0xA7, 0xBF, 0xAD, 0xDC, 0xA7, 0xC2, 0x60, 0xE2);

struct master_mix_output {
	IMMDevice *device;
	IAudioClient *client;
	IAudioRenderClient *render;
	uint32_t sample_rate;
	uint32_t channels;
	uint32_t buffer_frames;
	audio_resampler_t *resampler;
	pthread_mutex_t mutex;
	char *device_id;
	/* Latched by the audio thread when the device stops working (endpoint
	 * unplugged or disabled, audio service restarted); read by the UI
	 * thread through master_mix_output_lost(). A bool is all that is
	 * needed: the flag only ever goes from false to true, and the core
	 * discards the whole output once it saw it. */
	volatile bool lost;
};

/* KSDATAFORMAT_SUBTYPE_IEEE_FLOAT. Declared here so the format check does not
 * depend on which SDK header happens to pull in ksmedia.h. */
static const GUID guid_ieee_float = {
	0x00000003, 0x0000, 0x0010,
	{0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}
};

/*
 * Windows normally hands out a 32-bit float mix format, but not always: with
 * a 16/24-bit PCM endpoint or a third-party APO the shared-mode format can be
 * integer. This sink writes interleaved float32 and tells the resampler so, so
 * writing to anything else would produce noise. Refuse such a device with a
 * clear log message instead of playing garbage.
 */
static bool mix_format_is_float32(const WAVEFORMATEX *wfex)
{
	if (!wfex)
		return false;
	/* More channels than OBS' resampler can lay out (MAX_AV_PLANES). */
	if (wfex->nChannels == 0 || wfex->nChannels > MAX_AV_PLANES)
		return false;
	if (wfex->nSamplesPerSec == 0)
		return false;
	if (wfex->wBitsPerSample != 32)
		return false;
	if (wfex->wFormatTag == WAVE_FORMAT_IEEE_FLOAT)
		return true;

	if (wfex->wFormatTag != WAVE_FORMAT_EXTENSIBLE ||
	    wfex->cbSize < sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX))
		return false;

	const WAVEFORMATEXTENSIBLE *ext = (const WAVEFORMATEXTENSIBLE *)wfex;
	return memcmp(&ext->SubFormat, &guid_ieee_float, sizeof(GUID)) == 0;
}

/*
 * Bounded wait for the output lock. With the device opened at creation time
 * nothing on the audio path waits for an open any more; the only contender
 * left is a UI thread stopping or writing the same device. Waiting a few
 * milliseconds keeps that from stalling OBS' audio thread, and dropping a
 * single block is inaudible.
 */
#define OUTPUT_LOCK_TIMEOUT_MS 5

static bool output_lock_with_timeout(pthread_mutex_t *mutex)
{
	const uint64_t deadline =
		os_gettime_ns() + (uint64_t)OUTPUT_LOCK_TIMEOUT_MS * 1000000ULL;

	while (pthread_mutex_trylock(mutex) != 0) {
		if (os_gettime_ns() >= deadline)
			return false;
		os_sleep_ms(1);
	}
	return true;
}

static enum speaker_layout convert_speaker_layout(DWORD layout, WORD channels)
{
	switch (layout) {
	case KSAUDIO_SPEAKER_2POINT1:
		return SPEAKERS_2POINT1;
	case KSAUDIO_SPEAKER_SURROUND:
		return SPEAKERS_4POINT0;
	case KSAUDIO_SPEAKER_4POINT1:
		return SPEAKERS_4POINT1;
	case KSAUDIO_SPEAKER_5POINT1:
		return SPEAKERS_5POINT1;
	case KSAUDIO_SPEAKER_7POINT1:
		return SPEAKERS_7POINT1;
	}
	return (enum speaker_layout)channels;
}

/* Releases everything and stops the client. Caller must hold the mutex. */
static void output_stop_locked(struct master_mix_output *output)
{
	if (output->client)
		output->client->lpVtbl->Stop(output->client);

	safe_release(output->device);
	safe_release(output->client);
	safe_release(output->render);
	output->sample_rate = 0;
	output->channels = 0;
	output->buffer_frames = 0;
	audio_resampler_destroy(output->resampler);
	output->resampler = NULL;
}

/* Stops and releases the device. UI thread (or shutdown) only: it waits for
 * the lock, because the caller needs the device gone. */
static void output_stop(struct master_mix_output *output)
{
	if (!output)
		return;
	pthread_mutex_lock(&output->mutex);
	output_stop_locked(output);
	pthread_mutex_unlock(&output->mutex);
}

static void output_start(struct master_mix_output *output)
{
	pthread_mutex_lock(&output->mutex);

	const struct audio_output_info *info =
		audio_output_get_info(obs_get_audio());
	if (!info) {
		pthread_mutex_unlock(&output->mutex);
		return;
	}

	struct resample_info from = {
		info->samples_per_sec,
		AUDIO_FORMAT_FLOAT_PLANAR,
		info->speakers,
	};
	struct resample_info to;

	IMMDeviceEnumerator *immde = NULL;
	HRESULT hr = CoCreateInstance(&CLSID_MMDeviceEnumerator, NULL,
				      CLSCTX_ALL, &IID_IMMDeviceEnumerator,
				      (void **)&immde);
	if (FAILED(hr)) {
		do_log(LOG_WARNING,
		       "failed to create device enumerator: 0x%08lX", hr);
		pthread_mutex_unlock(&output->mutex);
		return;
	}

	if (strcmp(output->device_id, "default") == 0) {
		hr = immde->lpVtbl->GetDefaultAudioEndpoint(
			immde, eRender, eConsole, &output->device);
	} else {
		wchar_t w_id[512];
		os_utf8_to_wcs(output->device_id, 0, w_id, 512);
		hr = immde->lpVtbl->GetDevice(immde, w_id, &output->device);
	}
	if (FAILED(hr)) {
		do_log(LOG_WARNING, "failed to open output device: 0x%08lX",
		       hr);
		safe_release(immde);
		pthread_mutex_unlock(&output->mutex);
		return;
	}

	hr = output->device->lpVtbl->Activate(output->device, &IID_IAudioClient,
					      CLSCTX_ALL, NULL,
					      (void **)&output->client);
	if (FAILED(hr)) {
		do_log(LOG_WARNING,
		       "failed to activate audio client: 0x%08lX", hr);
		safe_release(immde);
		output_stop_locked(output);
		pthread_mutex_unlock(&output->mutex);
		return;
	}

	WAVEFORMATEX *wfex = NULL;
	hr = output->client->lpVtbl->GetMixFormat(output->client, &wfex);
	if (FAILED(hr)) {
		do_log(LOG_WARNING, "failed to get mix format: 0x%08lX", hr);
		safe_release(immde);
		output_stop_locked(output);
		pthread_mutex_unlock(&output->mutex);
		return;
	}

	/* The sink writes interleaved float32 (see mix_format_is_float32). */
	if (!mix_format_is_float32(wfex)) {
		do_log(LOG_WARNING,
		       "device mix format is not 32-bit float (%u ch, %u bit, "
		       "%lu Hz, tag 0x%04X); device output disabled",
		       (unsigned)wfex->nChannels, (unsigned)wfex->wBitsPerSample,
		       (unsigned long)wfex->nSamplesPerSec,
		       (unsigned)wfex->wFormatTag);
		CoTaskMemFree(wfex);
		safe_release(immde);
		output_stop_locked(output);
		pthread_mutex_unlock(&output->mutex);
		return;
	}

	/* Shared mode, 100 ms buffer. */
	hr = output->client->lpVtbl->Initialize(
		output->client, AUDCLNT_SHAREMODE_SHARED, 0, 10000000, 0, wfex,
		NULL);
	if (FAILED(hr)) {
		do_log(LOG_WARNING,
		       "failed to initialize audio client: 0x%08lX", hr);
		CoTaskMemFree(wfex);
		safe_release(immde);
		output_stop_locked(output);
		pthread_mutex_unlock(&output->mutex);
		return;
	}

	const WORD channels = wfex->nChannels;
	if (wfex->wFormatTag == WAVE_FORMAT_EXTENSIBLE) {
		WAVEFORMATEXTENSIBLE *ext = (WAVEFORMATEXTENSIBLE *)wfex;
		to.speakers = convert_speaker_layout(ext->dwChannelMask,
						     channels);
	} else {
		to.speakers = (enum speaker_layout)channels;
	}
	to.samples_per_sec = wfex->nSamplesPerSec;
	to.format = AUDIO_FORMAT_FLOAT;
	output->sample_rate = wfex->nSamplesPerSec;
	output->channels = channels;
	CoTaskMemFree(wfex);

	hr = output->client->lpVtbl->GetBufferSize(output->client,
						   &output->buffer_frames);
	if (FAILED(hr)) {
		safe_release(immde);
		output_stop_locked(output);
		pthread_mutex_unlock(&output->mutex);
		return;
	}

	hr = output->client->lpVtbl->GetService(
		output->client, &IID_IAudioRenderClient,
		(void **)&output->render);
	if (FAILED(hr)) {
		do_log(LOG_WARNING,
		       "failed to get render client: 0x%08lX", hr);
		safe_release(immde);
		output_stop_locked(output);
		pthread_mutex_unlock(&output->mutex);
		return;
	}

	output->resampler = audio_resampler_create(&to, &from);
	if (!output->resampler) {
		do_log(LOG_WARNING, "failed to create resampler");
		safe_release(immde);
		output_stop_locked(output);
		pthread_mutex_unlock(&output->mutex);
		return;
	}

	hr = output->client->lpVtbl->Start(output->client);
	if (FAILED(hr)) {
		do_log(LOG_WARNING, "failed to start audio client: 0x%08lX",
		       hr);
		safe_release(immde);
		output_stop_locked(output);
		pthread_mutex_unlock(&output->mutex);
		return;
	}

	safe_release(immde);
	do_log(LOG_INFO, "device output started: %u Hz, %u ch",
	       output->sample_rate, output->channels);
	pthread_mutex_unlock(&output->mutex);
}

/* Latches "this client is done" and says why, once.
 *
 * A removed endpoint fails every following call, so logging per block would
 * flood the log with the same line. WASAPI reports an unplugged or disabled
 * device as AUDCLNT_E_DEVICE_INVALIDATED and a restarted audio service as
 * AUDCLNT_E_SERVICE_NOT_RUNNING; neither client ever becomes usable again. */
static void output_mark_lost(struct master_mix_output *output, HRESULT hr)
{
	if (!output->lost)
		do_log(LOG_WARNING,
		       "device output lost (0x%08lX); the device is opened again "
		       "when it is back",
		       hr);
	output->lost = true;
}

void master_mix_output_audio(struct master_mix_output *output,
			     struct obs_audio_data *audio)
{
	if (!output || !audio)
		return;

	/* The device was opened when the output was created; without one (no
	 * device selected, open failed) there is nothing to write. */
	if (!output_lock_with_timeout(&output->mutex))
		return;
	if (!output->resampler || output->lost) {
		/* A lost device is skipped for good: the core reopens it as a new
		 * output once it is back, and until then every call here would
		 * only fail again. */
		pthread_mutex_unlock(&output->mutex);
		return;
	}

	uint8_t *resample_data[MAX_AV_PLANES];
	uint32_t resample_frames = 0;
	uint64_t ts_offset = 0;
	const bool success = audio_resampler_resample(
		output->resampler, resample_data, &resample_frames, &ts_offset,
		(const uint8_t *const *)audio->data, (uint32_t)audio->frames);
	if (!success) {
		pthread_mutex_unlock(&output->mutex);
		return;
	}

	/* Overflow guard: if the device is running behind, drop this block
	 * instead of failing and restarting the client. */
	UINT32 pad = 0;
	HRESULT hr = output->client->lpVtbl->GetCurrentPadding(output->client,
							       &pad);
	if (FAILED(hr)) {
		/* This is where a removed endpoint shows up on a running client. */
		output_mark_lost(output, hr);
		pthread_mutex_unlock(&output->mutex);
		return;
	}
	if (pad + resample_frames > output->buffer_frames) {
		pthread_mutex_unlock(&output->mutex);
		return;
	}

	BYTE *device_buffer = NULL;
	hr = output->render->lpVtbl->GetBuffer(output->render, resample_frames,
					       &device_buffer);
	if (FAILED(hr)) {
		output_mark_lost(output, hr);
		pthread_mutex_unlock(&output->mutex);
		return;
	}

	memcpy(device_buffer, resample_data[0],
	       (size_t)resample_frames * output->channels * sizeof(float));
	hr = output->render->lpVtbl->ReleaseBuffer(output->render,
						   resample_frames, 0);
	if (FAILED(hr))
		output_mark_lost(output, hr);

	pthread_mutex_unlock(&output->mutex);
}

struct master_mix_output *master_mix_output_create(const char *device_id)
{
	struct master_mix_output *output =
		bzalloc(sizeof(struct master_mix_output));
	output->device_id = bstrdup(device_id ? device_id : "");
	if (pthread_mutex_init(&output->mutex, NULL) != 0) {
		bfree(output->device_id);
		bfree(output);
		return NULL;
	}

	/* Open here, on the caller's (UI) thread - never on the audio thread. */
	if (output->device_id && *output->device_id) {
		output_start(output);
		/* Every failure path in output_start() clears the render client
		 * (directly or through output_stop_locked()), so a NULL there is
		 * "this device is not open". Without that check the core saw a
		 * perfectly valid object and never reported the failure. */
		if (!output->render) {
			master_mix_output_destroy(output);
			return NULL;
		}
	}

	return output;
}

void master_mix_output_destroy(struct master_mix_output *output)
{
	if (!output)
		return;
	output_stop(output);
	pthread_mutex_destroy(&output->mutex);
	bfree(output->device_id);
	bfree(output);
}

const char *master_mix_output_get_device_id(
	const struct master_mix_output *output)
{
	return output ? output->device_id : NULL;
}

bool master_mix_output_lost(const struct master_mix_output *output)
{
	return output ? output->lost : false;
}

char *master_mix_default_output_device_id(void)
{
	IMMDeviceEnumerator *enumerator = NULL;
	IMMDevice *device = NULL;
	LPWSTR w_id = NULL;
	char *id = NULL;

	/* OBS' UI thread already has COM initialised. RPC_E_CHANGED_MODE means
	 * it is apartment-threaded and has to stay that way - everything here
	 * works in both models, so that failure is not an error. */
	const HRESULT init = CoInitializeEx(NULL, COINIT_MULTITHREADED);
	const bool uninit = SUCCEEDED(init);

	HRESULT hr = CoCreateInstance(&CLSID_MMDeviceEnumerator, NULL,
				      CLSCTX_ALL, &IID_IMMDeviceEnumerator,
				      (void **)&enumerator);
	if (SUCCEEDED(hr))
		hr = enumerator->lpVtbl->GetDefaultAudioEndpoint(
			enumerator, eRender, eConsole, &device);
	if (SUCCEEDED(hr))
		hr = device->lpVtbl->GetId(device, &w_id);
	if (SUCCEEDED(hr) && w_id) {
		/* -1 converts the terminating NUL as well, so the copy is a
		 * plain C string. */
		const int bytes = WideCharToMultiByte(CP_UTF8, 0, w_id, -1,
						      NULL, 0, NULL, NULL);
		if (bytes > 0) {
			id = bzalloc((size_t)bytes);
			if (!WideCharToMultiByte(CP_UTF8, 0, w_id, -1, id, bytes,
						 NULL, NULL)) {
				bfree(id);
				id = NULL;
			}
		}
	}

	if (w_id)
		CoTaskMemFree(w_id);
	safe_release(device);
	safe_release(enumerator);
	if (uninit)
		CoUninitialize();

	return id;
}
