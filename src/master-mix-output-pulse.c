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

/*
 * PulseAudio / PipeWire (via the PulseAudio compatibility layer) device
 * output for Linux. This is a trimmed adaptation of the battle-tested
 * pulse backend of exeldro's "Audio Monitor" plugin (audio-monitor-pulse.c,
 * GPL-2.0):
 *
 *  - a single ref-counted threaded mainloop + context shared by all
 *    outputs,
 *  - the device is opened when the output is created (UI thread), never on
 *    the audio thread, which only writes,
 *  - resample from the OBS mix format (float planar, mix rate) to the
 *    device format (float interleaved, device rate) via audio_resampler,
 *  - a byte ring buffer drained synchronously on the OBS audio thread under
 *    the PulseAudio mainloop lock, with the stream uncorked only once a full
 *    buffer is queued. Which OBS header provides that FIFO differs between
 *    releases - util/circlebuf.h up to OBS 32, util/deque.h from 33 on -
 *    so it comes from "obs-ring-buffer.h", which wraps whichever one the
 *    installed OBS headers actually ship.
 *
 * Removed relative to the reference: per-source volume / mono / balance
 * (the master gain is applied by the core before the bus reaches this
 * sink) and the network port path. The stream name is fixed to
 * "Master Audio Mix".
 */

#include <obs.h>
#include <util/threading.h>
#include <util/platform.h>
#include <media-io/audio-resampler.h>

#include "obs-ring-buffer.h"

#include <inttypes.h>
#include <string.h>

#include <pulse/mainloop.h>
#include <pulse/stream.h>
#include <pulse/introspect.h>
#include <pulse/thread-mainloop.h>

#include "master-mix-output.h"

/* Shared PulseAudio context */

static uint_fast32_t pulseaudio_refs = 0;
static pthread_mutex_t pulseaudio_mutex = PTHREAD_MUTEX_INITIALIZER;
static pa_threaded_mainloop *pulseaudio_mainloop = NULL;
static pa_context *pulseaudio_context = NULL;

struct master_mix_output {
	pa_stream *stream;
	pa_buffer_attr attr;
	enum speaker_layout speakers;
	pa_sample_format_t format;
	uint_fast32_t samples_per_sec;
	uint_fast32_t bytes_per_frame;
	uint_fast8_t channels;

	mm_ring_buffer new_data;

	audio_resampler_t *resampler;
	pthread_mutex_t mutex;
	char *device_id;
	/* The sink the stream actually landed on when it was opened. "default"
	 * is resolved to a name before connecting, and the server may still have
	 * picked a device, so this is the only reliable thing to compare against
	 * later (see do_stream_write). */
	char *sink_name;
	/* Latched by the audio thread when the stream stops working (its sink
	 * was unplugged) or was moved to another sink; read by the UI thread
	 * through master_mix_output_lost(). Only ever false -> true, and the
	 * core discards the whole output once it saw it. */
	volatile bool lost;
};

struct pulseaudio_default_output {
	char *default_sink_name;
};

static void pulseaudio_lock(void)
{
	pa_threaded_mainloop_lock(pulseaudio_mainloop);
}

static void pulseaudio_unlock(void)
{
	pa_threaded_mainloop_unlock(pulseaudio_mainloop);
}

static void pulseaudio_wait(void)
{
	pa_threaded_mainloop_wait(pulseaudio_mainloop);
}

static void pulseaudio_signal(int wait_for_accept)
{
	pa_threaded_mainloop_signal(pulseaudio_mainloop, wait_for_accept);
}

static void pulseaudio_context_state_changed(pa_context *c, void *userdata)
{
	UNUSED_PARAMETER(userdata);
	UNUSED_PARAMETER(c);

	pulseaudio_signal(0);
}

static pa_proplist *pulseaudio_properties(void)
{
	pa_proplist *p = pa_proplist_new();

	pa_proplist_sets(p, PA_PROP_APPLICATION_NAME, "OBS");
	pa_proplist_sets(p, PA_PROP_APPLICATION_ICON_NAME, "obs");
	pa_proplist_sets(p, PA_PROP_MEDIA_ROLE, "production");

	return p;
}

static void pulseaudio_init_context(void)
{
	pulseaudio_lock();

	pa_proplist *p = pulseaudio_properties();
	pulseaudio_context = pa_context_new_with_proplist(
		pa_threaded_mainloop_get_api(pulseaudio_mainloop),
		"OBS-MasterAudioMix", p);

	pa_context_set_state_callback(pulseaudio_context,
				      pulseaudio_context_state_changed, NULL);

	pa_context_connect(pulseaudio_context, NULL, PA_CONTEXT_NOAUTOSPAWN,
			   NULL);
	pa_proplist_free(p);

	pulseaudio_unlock();
}

static int_fast32_t pulseaudio_init(void)
{
	pthread_mutex_lock(&pulseaudio_mutex);

	if (pulseaudio_refs == 0) {
		pulseaudio_mainloop = pa_threaded_mainloop_new();
		pa_threaded_mainloop_start(pulseaudio_mainloop);

		pulseaudio_init_context();
	}

	pulseaudio_refs++;

	pthread_mutex_unlock(&pulseaudio_mutex);

	return 0;
}

static int_fast32_t pulseaudio_context_ready(void)
{
	pulseaudio_lock();

	if (!PA_CONTEXT_IS_GOOD(pa_context_get_state(pulseaudio_context))) {
		pulseaudio_unlock();
		return -1;
	}

	while (pa_context_get_state(pulseaudio_context) != PA_CONTEXT_READY)
		pulseaudio_wait();

	pulseaudio_unlock();
	return 0;
}

static int_fast32_t pulseaudio_get_server_info(pa_server_info_cb_t cb,
					       void *userdata)
{
	if (pulseaudio_context_ready() < 0)
		return -1;

	pulseaudio_lock();

	pa_operation *op =
		pa_context_get_server_info(pulseaudio_context, cb, userdata);
	if (!op) {
		pulseaudio_unlock();
		return -1;
	}
	while (pa_operation_get_state(op) == PA_OPERATION_RUNNING)
		pulseaudio_wait();
	pa_operation_unref(op);

	pulseaudio_unlock();
	return 0;
}

static pa_stream *pulseaudio_stream_new(const char *name,
					const pa_sample_spec *ss,
					const pa_channel_map *map)
{
	if (pulseaudio_context_ready() < 0)
		return NULL;

	pulseaudio_lock();

	pa_proplist *p = pulseaudio_properties();
	pa_stream *s = pa_stream_new_with_proplist(pulseaudio_context, name,
						   ss, map, p);
	pa_proplist_free(p);

	pulseaudio_unlock();
	return s;
}

static int_fast32_t pulseaudio_connect_playback(pa_stream *s,
						const char *name,
						const pa_buffer_attr *attr,
						pa_stream_flags_t flags)
{
	if (pulseaudio_context_ready() < 0)
		return -1;

	size_t dev_len = strlen(name);
	char *device = bzalloc(dev_len + 1);
	memcpy(device, name, dev_len);

	pulseaudio_lock();
	int_fast32_t ret =
		pa_stream_connect_playback(s, device, attr, flags, NULL, NULL);
	pulseaudio_unlock();

	bfree(device);
	return ret;
}

static void pulseaudio_default_devices(pa_context *c,
				       const pa_server_info *i, void *userdata)
{
	UNUSED_PARAMETER(c);
	struct pulseaudio_default_output *d =
		(struct pulseaudio_default_output *)userdata;
	/* An error callback (i == NULL) has no server name; leaving the field
	 * empty makes get_default_id() report "no device" instead of
	 * dereferencing NULL. */
	if (i && i->default_sink_name)
		d->default_sink_name = bstrdup(i->default_sink_name);
	pulseaudio_signal(0);
}

static void get_default_id(char **id)
{
	struct pulseaudio_default_output *pdo =
		bzalloc(sizeof(struct pulseaudio_default_output));
	pulseaudio_get_server_info((pa_server_info_cb_t)pulseaudio_default_devices,
				   (void *)pdo);

	if (!pdo->default_sink_name || !*pdo->default_sink_name) {
		*id = NULL;
	} else {
		*id = pdo->default_sink_name;
	}

	bfree(pdo);
}

static void pulseaudio_server_info(pa_context *c, const pa_server_info *i,
				   void *userdata)
{
	UNUSED_PARAMETER(c);
	UNUSED_PARAMETER(userdata);

	blog(LOG_INFO, "Server name: '%s %s'", i->server_name,
	     i->server_version);

	pulseaudio_signal(0);
}

static int_fast32_t pulseaudio_get_sink_info(pa_sink_info_cb_t cb,
					     const char *name, void *userdata)
{
	if (pulseaudio_context_ready() < 0)
		return -1;

	pulseaudio_lock();

	pa_operation *op = pa_context_get_sink_info_by_name(
		pulseaudio_context, name, cb, userdata);
	if (!op) {
		pulseaudio_unlock();
		return -1;
	}
	while (pa_operation_get_state(op) == PA_OPERATION_RUNNING)
		pulseaudio_wait();
	pa_operation_unref(op);

	pulseaudio_unlock();

	return 0;
}

static enum audio_format pulseaudio_to_obs_audio_format(pa_sample_format_t format)
{
	switch (format) {
	case PA_SAMPLE_U8:
		return AUDIO_FORMAT_U8BIT;
	case PA_SAMPLE_S16LE:
		return AUDIO_FORMAT_16BIT;
	case PA_SAMPLE_S32LE:
		return AUDIO_FORMAT_32BIT;
	case PA_SAMPLE_FLOAT32LE:
		return AUDIO_FORMAT_FLOAT;
	default:
		return AUDIO_FORMAT_UNKNOWN;
	}
}

static pa_channel_map pulseaudio_channel_map(enum speaker_layout layout)
{
	pa_channel_map ret;

	ret.map[0] = PA_CHANNEL_POSITION_FRONT_LEFT;
	ret.map[1] = PA_CHANNEL_POSITION_FRONT_RIGHT;
	ret.map[2] = PA_CHANNEL_POSITION_FRONT_CENTER;
	ret.map[3] = PA_CHANNEL_POSITION_LFE;
	ret.map[4] = PA_CHANNEL_POSITION_REAR_LEFT;
	ret.map[5] = PA_CHANNEL_POSITION_REAR_RIGHT;
	ret.map[6] = PA_CHANNEL_POSITION_SIDE_LEFT;
	ret.map[7] = PA_CHANNEL_POSITION_SIDE_RIGHT;

	switch (layout) {
	case SPEAKERS_MONO:
		ret.channels = 1;
		ret.map[0] = PA_CHANNEL_POSITION_MONO;
		break;

	case SPEAKERS_STEREO:
		ret.channels = 2;
		break;

	case SPEAKERS_2POINT1:
		ret.channels = 3;
		ret.map[2] = PA_CHANNEL_POSITION_LFE;
		break;

	case SPEAKERS_4POINT0:
		ret.channels = 4;
		ret.map[3] = PA_CHANNEL_POSITION_REAR_CENTER;
		break;

	case SPEAKERS_4POINT1:
		ret.channels = 5;
		ret.map[4] = PA_CHANNEL_POSITION_REAR_CENTER;
		break;

	case SPEAKERS_5POINT1:
		ret.channels = 6;
		break;

	case SPEAKERS_7POINT1:
		ret.channels = 8;
		break;

	case SPEAKERS_UNKNOWN:
	default:
		ret.channels = 0;
		break;
	}

	return ret;
}

static enum speaker_layout
pulseaudio_channels_to_obs_speakers(uint_fast32_t channels)
{
	switch (channels) {
	case 0:
		return SPEAKERS_UNKNOWN;
	case 1:
		return SPEAKERS_MONO;
	case 2:
		return SPEAKERS_STEREO;
	case 3:
		return SPEAKERS_2POINT1;
	case 4:
		return SPEAKERS_4POINT0;
	case 5:
		return SPEAKERS_4POINT1;
	case 6:
		return SPEAKERS_5POINT1;
	case 8:
		return SPEAKERS_7POINT1;
	default:
		return SPEAKERS_UNKNOWN;
	}
}

static void pulseaudio_sink_info(pa_context *c, const pa_sink_info *i,
				 int eol, void *userdata)
{
	UNUSED_PARAMETER(c);
	struct master_mix_output *data = userdata;
	/* An error occurred */
	if (eol < 0) {
		data->format = PA_SAMPLE_INVALID;
		goto skip;
	}
	/* Terminating call for multi instance callbacks */
	if (eol > 0)
		goto skip;

	blog(LOG_INFO, "Audio format: %s, %" PRIu32 " Hz, %" PRIu8
		       " channels",
	     pa_sample_format_to_string(i->sample_spec.format),
	     i->sample_spec.rate, i->sample_spec.channels);

	pa_sample_format_t format = i->sample_spec.format;
	if (pulseaudio_to_obs_audio_format(format) == AUDIO_FORMAT_UNKNOWN) {
		format = PA_SAMPLE_FLOAT32LE;

		blog(LOG_INFO,
		     "Sample format %s not supported by OBS,"
		     "using %s instead for playback",
		     pa_sample_format_to_string(i->sample_spec.format),
		     pa_sample_format_to_string(format));
	}

	uint8_t channels = i->sample_spec.channels;
	if (pulseaudio_channels_to_obs_speakers(channels) == SPEAKERS_UNKNOWN) {
		channels = 2;

		blog(LOG_INFO,
		     "%c channels not supported by OBS,"
		     "using %c instead for playback",
		     i->sample_spec.channels, channels);
	}

	data->format = format;
	data->samples_per_sec = i->sample_spec.rate;
	data->channels = channels;
skip:
	pulseaudio_signal(0);
}

/* Per-output lifecycle */

/*
 * Bounded wait for the output lock. The device is opened once, when the output
 * is created, so nothing on the audio path waits for an open any more; the
 * remaining contender is a UI thread stopping or writing the same device.
 * Waiting a few milliseconds keeps that from stalling OBS' audio thread, and
 * dropping a single block is inaudible.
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

static void output_stop(struct master_mix_output *output)
{
	if (!output)
		return;

	pthread_mutex_lock(&output->mutex);

	if (output->stream) {
		pulseaudio_lock();
		pa_stream_disconnect(output->stream);
		pa_stream_unref(output->stream);
		pulseaudio_unlock();

		output->stream = NULL;
	}

	blog(LOG_INFO, "Stopped output in '%s'", output->device_id);

	mm_ring_buffer_free(&output->new_data);
	/* A failed start() can reach this with no resampler yet. */
	if (output->resampler) {
		audio_resampler_destroy(output->resampler);
		output->resampler = NULL;
	}

	pthread_mutex_unlock(&output->mutex);
}

/* Waits until the connected stream is usable. pa_stream_connect_playback()
 * only queues the request: a wrong or vanished sink fails it asynchronously
 * ("no such entity"), the call still returns 0, and the stream would never
 * appear in the server. Polling the state keeps this bounded (2 s) and on the
 * caller's thread; the audio path is not involved. */
static bool pulseaudio_stream_ready(pa_stream *s)
{
	const uint64_t deadline = os_gettime_ns() + 2000000000ULL;

	for (;;) {
		pulseaudio_lock();
		const pa_stream_state_t state = pa_stream_get_state(s);
		pulseaudio_unlock();

		if (state == PA_STREAM_READY)
			return true;
		/* FAILED or TERMINATED: waiting longer cannot help. */
		if (!PA_STREAM_IS_GOOD(state))
			return false;
		if (os_gettime_ns() >= deadline)
			return false;

		os_sleep_ms(5);
	}
}

static void output_start(struct master_mix_output *output)
{
	if (!output)
		return;

	pthread_mutex_lock(&output->mutex);

	pulseaudio_init();

	/* The sink name every following call has to use. "default" is a combo
	 * box id, not a sink: PulseAudio has no sink by that name, so resolving
	 * it to the server's default sink name first is not optional. */
	char *device = NULL;
	if (strcmp(output->device_id, "default") == 0) {
		get_default_id(&device);
	} else {
		device = bstrdup(output->device_id);
	}
	if (!device) {
		pthread_mutex_unlock(&output->mutex);
		return;
	}

	if (pulseaudio_get_server_info(pulseaudio_server_info,
				       (void *)output) < 0) {
		blog(LOG_ERROR, "Unable to get server info!");
		goto fail;
	}
	if (pulseaudio_get_sink_info(pulseaudio_sink_info, device,
				     (void *)output) < 0) {
		blog(LOG_ERROR, "Unable to get sink info!");
		goto fail;
	}

	if (output->format == PA_SAMPLE_INVALID) {
		blog(LOG_ERROR, "An error occurred while getting the sink info!");
		goto fail;
	}

	pa_sample_spec spec;
	spec.format = output->format;
	spec.rate = (uint32_t)output->samples_per_sec;
	spec.channels = output->channels;

	if (!pa_sample_spec_valid(&spec)) {
		blog(LOG_ERROR, "Sample spec is not valid");
		goto fail;
	}

	const struct audio_output_info *info = audio_output_get_info(obs_get_audio());

	struct resample_info from = {.samples_per_sec = info->samples_per_sec,
				     .speakers = info->speakers,
				     .format = AUDIO_FORMAT_FLOAT_PLANAR};
	struct resample_info to = {
		.samples_per_sec = (uint32_t)output->samples_per_sec,
		.speakers =
			pulseaudio_channels_to_obs_speakers(output->channels),
		.format = pulseaudio_to_obs_audio_format(output->format)};

	output->resampler = audio_resampler_create(&to, &from);

	if (!output->resampler) {
		blog(LOG_WARNING, "%s: %s", __FUNCTION__,
		     "Failed to create resampler");
		goto fail;
	}

	output->speakers =
		pulseaudio_channels_to_obs_speakers(spec.channels);
	output->bytes_per_frame = pa_frame_size(&spec);

	pa_channel_map channel_map =
		pulseaudio_channel_map(output->speakers);

	output->stream = pulseaudio_stream_new("Master Audio Mix", &spec,
					       &channel_map);
	if (!output->stream) {
		blog(LOG_ERROR, "Unable to create stream");
		goto fail;
	}

	output->attr.fragsize = (uint32_t)-1;
	output->attr.maxlength = (uint32_t)-1;
	output->attr.minreq = (uint32_t)-1;
	output->attr.prebuf = (uint32_t)-1;
	output->attr.tlength = pa_usec_to_bytes(25000, &spec);

	pa_stream_flags_t flags = PA_STREAM_INTERPOLATE_TIMING |
				  PA_STREAM_AUTO_TIMING_UPDATE |
				  PA_STREAM_START_CORKED;

	if (pulseaudio_connect_playback(output->stream, device,
					&output->attr, flags) < 0) {
		blog(LOG_ERROR, "Unable to connect to stream");
		goto fail;
	}

	/* Only a READY stream really plays; "Started output" for anything else
	 * would be a lie in the log (and in the dock). */
	if (!pulseaudio_stream_ready(output->stream)) {
		blog(LOG_ERROR,
		     "Stream for '%s' did not become ready - is the sink "
		     "still present?",
		     device);
		goto fail;
	}

	blog(LOG_INFO, "Started output in '%s'", device);

	/* Remember where the stream really plays. A sink that is removed later
	 * does not terminate it - PulseAudio moves the stream to another sink
	 * and it stays READY - so this name is what tells the audio thread that
	 * the device the user selected is gone. */
	pulseaudio_lock();
	const char *connected_sink = pa_stream_get_device_name(output->stream);
	output->sink_name = connected_sink ? bstrdup(connected_sink) : NULL;
	pulseaudio_unlock();

	mm_ring_buffer_init(&output->new_data);

	bfree(device);
	pthread_mutex_unlock(&output->mutex);
	return;

fail:
	bfree(device);
	/* output_stop() takes output->mutex itself, so release it first. It is
	 * safe on a partially initialised output (NULL stream/resampler). */
	pthread_mutex_unlock(&output->mutex);
	output_stop(output);
}

static void do_stream_write(void *param)
{
	struct master_mix_output *data = param;
	uint8_t *buffer = NULL;

	pulseaudio_lock();

	/* A stream that lost its server fails, and no write into it can succeed
	 * any more. Say it once and let the core reopen the device. */
	if (pa_stream_get_state(data->stream) != PA_STREAM_READY) {
		if (!data->lost) {
			blog(LOG_WARNING,
			     "Stream for '%s' stopped; the device is opened again "
			     "when it is back",
			     data->device_id);
		}
		data->lost = true;
		goto finish;
	}

	/* A sink that disappears does not terminate the stream: PulseAudio moves
	 * it to another sink and it stays READY, so the writes keep succeeding.
	 * For the plugin the selected device is gone all the same - the mix
	 * would play on a device the user did not pick, and the dock would keep
	 * naming the old one. Treat a stream that is no longer on its sink like
	 * a stopped one, so the core keeps the selection and reopens the device
	 * when it is back. */
	const char *current_sink = pa_stream_get_device_name(data->stream);
	if (current_sink && data->sink_name &&
	    strcmp(current_sink, data->sink_name) != 0) {
		if (!data->lost) {
			blog(LOG_WARNING,
			     "Stream for '%s' moved to '%s'; the device counts as "
			     "gone and is reopened when it is back",
			     data->device_id, current_sink);
		}
		data->lost = true;
		goto finish;
	}

	/* If we have grown a large buffer internally, grow the pulse buffer
	 * to match so we can write our data out. */
	if (mm_ring_buffer_size(&data->new_data) > data->attr.tlength * 2) {
		data->attr.fragsize = (uint32_t)-1;
		data->attr.maxlength = (uint32_t)-1;
		data->attr.prebuf = (uint32_t)-1;
		data->attr.minreq = (uint32_t)-1;
		data->attr.tlength = (uint32_t)mm_ring_buffer_size(
			&data->new_data);
		pa_stream_set_buffer_attr(data->stream, &data->attr, NULL,
					  NULL);
	}

	/* Buffer up enough data before we start playing. */
	if (pa_stream_is_corked(data->stream)) {
		if (mm_ring_buffer_size(&data->new_data) >=
		    data->attr.tlength) {
			pa_stream_cork(data->stream, 0, NULL, NULL);
		} else {
			goto finish;
		}
	}

	while (mm_ring_buffer_size(&data->new_data) > 0) {
		size_t bytesToFill = mm_ring_buffer_size(&data->new_data);
		if (pa_stream_begin_write(data->stream, (void **)&buffer,
					  &bytesToFill))
			goto finish;

		/* PA may request we submit more or less data than we have.
		 * Wait for more data if we cannot perform a full write. */
		if (bytesToFill > mm_ring_buffer_size(&data->new_data)) {
			pa_stream_cancel_write(data->stream);
			goto finish;
		}

		mm_ring_buffer_pop_front(&data->new_data, buffer, bytesToFill);

		if (pa_stream_write(data->stream, buffer, bytesToFill, NULL, 0LL,
				    PA_SEEK_RELATIVE) < 0) {
			/* The server dropped the stream under us. */
			data->lost = true;
			goto finish;
		}
	}
finish:
	pulseaudio_unlock();
}

/* Interface */

struct master_mix_output *master_mix_output_create(const char *device_id)
{
	struct master_mix_output *output =
		bzalloc(sizeof(struct master_mix_output));
	output->device_id = bstrdup(device_id ? device_id : "");
	pthread_mutex_init(&output->mutex, NULL);

	/* Open here, on the caller's (UI) thread - never on the audio thread:
	 * pulseaudio_init() and the sink introspection can block for a long
	 * time. */
	if (output->device_id && *output->device_id) {
		output_start(output);
		/* output_start() leaves the stream NULL when the sink does not
		 * exist or never became ready, and logs why. Handing that object
		 * to the caller as if it worked is what kept the dock from ever
		 * showing the failure: the core only reports an error when there
		 * is no output at all. */
		if (!output->stream) {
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
	/* The shared PulseAudio context lives for the process lifetime
	 * (same as the reference implementation), so the refcount is not
	 * decremented here. */
	pthread_mutex_destroy(&output->mutex);
	bfree(output->device_id);
	bfree(output->sink_name);
	bfree(output);
}

void master_mix_output_audio(struct master_mix_output *output,
			     struct obs_audio_data *audio)
{
	if (!output)
		return;

	/* The device was opened when the output was created; without one (no
	 * device selected, open failed) there is nothing to write. */
	if (!output_lock_with_timeout(&output->mutex))
		return;
	if (!output->resampler || output->lost) {
		/* A lost stream is skipped for good: the core reopens the device
		 * as a new output once it is back, and until then a write could
		 * only fail and the internal buffer would grow without bound. */
		pthread_mutex_unlock(&output->mutex);
		return;
	}

	uint8_t *resample_data[MAX_AV_PLANES];
	uint32_t resample_frames;
	uint64_t ts_offset;
	bool success = audio_resampler_resample(
		output->resampler, resample_data, &resample_frames,
		&ts_offset, (const uint8_t *const *)audio->data,
		(uint32_t)audio->frames);
	if (!success) {
		pthread_mutex_unlock(&output->mutex);
		return;
	}

	size_t bytes = output->bytes_per_frame * resample_frames;

	mm_ring_buffer_push_back(&output->new_data, resample_data[0],
				 bytes);
	do_stream_write(output);
	pthread_mutex_unlock(&output->mutex);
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

/* Server info query of its own: a plain mainloop, not the shared threaded one,
 * because this runs once while the dock refreshes and must not take the lock
 * the audio thread writes under. */
struct default_sink_query {
	char *sink_name;
	bool done;
};

static void default_sink_info(pa_context *c, const pa_server_info *i,
			      void *userdata)
{
	UNUSED_PARAMETER(c);
	struct default_sink_query *q = (struct default_sink_query *)userdata;

	if (i && i->default_sink_name && *i->default_sink_name)
		q->sink_name = bstrdup(i->default_sink_name);
	q->done = true;
}

static void default_sink_state(pa_context *c, void *userdata)
{
	struct default_sink_query *q = (struct default_sink_query *)userdata;

	switch (pa_context_get_state(c)) {
	case PA_CONTEXT_READY: {
		pa_operation *op =
			pa_context_get_server_info(c, default_sink_info, q);
		if (op)
			pa_operation_unref(op);
		break;
	}
	case PA_CONTEXT_FAILED:
	case PA_CONTEXT_TERMINATED:
		q->done = true;
		break;
	default:
		break;
	}
}

char *master_mix_default_output_device_id(void)
{
	struct default_sink_query q = {0};
	pa_mainloop *mainloop = pa_mainloop_new();
	if (!mainloop)
		return NULL;

	pa_context *context = pa_context_new(pa_mainloop_get_api(mainloop),
					     "OBS-MasterAudioMix");
	if (!context) {
		pa_mainloop_free(mainloop);
		return NULL;
	}

	pa_context_set_state_callback(context, default_sink_state, &q);
	if (pa_context_connect(context, NULL, PA_CONTEXT_NOAUTOSPAWN, NULL) < 0)
		q.done = true;

	/* Bounded: the dock asks for this while OBS runs, so a server that stopped
	 * answering must not freeze the UI thread. */
	const uint64_t deadline = os_gettime_ns() + 1000000000ULL;
	while (!q.done && os_gettime_ns() < deadline) {
		if (pa_mainloop_prepare(mainloop, 100000) < 0 ||
		    pa_mainloop_poll(mainloop) < 0 ||
		    pa_mainloop_dispatch(mainloop) < 0)
			break;
	}

	pa_context_disconnect(context);
	pa_context_unref(context);
	pa_mainloop_free(mainloop);

	return q.sink_name;
}
