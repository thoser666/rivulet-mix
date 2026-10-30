/*
 * Master Audio Mix plugin for OBS Studio
 *
 * Copyright (C) 2026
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

#include <obs-module.h>
#include <obs-frontend-api.h>
#include <callback/calldata.h>
#include <util/dstr.h>
#include <util/platform.h>
#include <util/threading.h>

#include <math.h>
#include <string.h>

#include "master-mix.h"
#include "master-mix-dsp.h"
#include "master-mix-output.h"
#include "master-mix-ts.h"

/* ---------------------------------------------------------------------- */
/* Internal state                                                          */
/* ---------------------------------------------------------------------- */

struct master_mix {
	bool active;

	/* Audio parameters of OBS' audio output (mix rate). */
	uint32_t sample_rate;
	enum audio_format format;
	enum speaker_layout speakers;
	int channels;

	/* Per-track capture buffers, planar float:
	 * mix_buffers[mix][channel * frames + frame] */
	float *mix_buffers[MASTER_MIX_MAX_TRACKS];
	size_t mix_frames;
	size_t last_frames;

	/* Summed master bus, planar float. */
	float *bus;

	/* Audio-thread bookkeeping. The audio output calls every connected
	 * mix callback once per cycle; we sum all six mixes per cycle and
	 * finalise when the last one arrived. */
	uint32_t received;
	uint32_t expected_mask;
	uint64_t cycle;
	uint64_t seen_cycle[MASTER_MIX_MAX_TRACKS];
	float track_peaks_pending[MASTER_MIX_MAX_TRACKS];
	uint64_t last_timestamp;

	/* Control state (UI thread writes, audio thread reads). */
	pthread_mutex_t ctrl_mutex;
	float gain;
	bool muted;
	bool monitoring;

	/* Level snapshot (audio thread writes, UI thread reads). */
	pthread_mutex_t levels_mutex;
	struct master_mix_levels levels;

	/* Direct device output (Audio Monitor architecture) and the
	 * plugin-owned bus source (OBS monitoring / routing path). */
	struct master_mix_output *output;
	char *output_device_id;
	obs_source_t *source;

	/* "Trim All Sources" mode: scales every routed source's volume by
	 * the master gain, tracking per-source base volumes. Only touched
	 * from the UI thread (dock callbacks + periodic sync). */
	bool trim_mode;
	struct trim_entry *trim_entries;
	size_t trim_count;
	size_t trim_cap;
	bool trim_updating;
	uint64_t last_trim_sync;
};

static struct master_mix g_mix;

/* Profile directory the settings are (or will be) stored in. Only touched
 * from the UI thread. Kept across init/shutdown so a profile switch can
 * flush the previous profile before loading the new one. */
static char *g_profile_path = NULL;

#define MASTER_MIX_SETTINGS_FILE "master-audio-mix.json"

/* ---------------------------------------------------------------------- */
/* Audio thread                                                            */
/* ---------------------------------------------------------------------- */

static void finalise_master(struct master_mix *mix)
{
	const int channels = mix->channels;
	const size_t frames = mix->last_frames ? mix->last_frames
					       : mix->mix_frames;

	/* Read control state once per block. In Trim All Sources mode the
	 * fader already acts on every source (the real mix), so the bus
	 * itself must not apply the gain again - the meter then shows the
	 * actual trimmed mix. */
	float gain;
	pthread_mutex_lock(&mix->ctrl_mutex);
	gain = mix->muted ? 0.0f : (mix->trim_mode ? 1.0f : mix->gain);
	pthread_mutex_unlock(&mix->ctrl_mutex);

	float pre_peak = 0.0f;
	float post_peak = 0.0f;
	master_mix_dsp_finalise(mix->bus, (const float *const *)mix->mix_buffers,
				MASTER_MIX_MAX_TRACKS, channels, frames, gain,
				&pre_peak, &post_peak);

	/* Publish the level snapshot. */
	pthread_mutex_lock(&mix->levels_mutex);
	struct master_mix_levels *lv = &mix->levels;
	lv->active = true;
	lv->pre_peak = pre_peak;
	lv->peak = post_peak;
	lv->clipping = pre_peak > 1.0f;
	lv->peak_hold = master_mix_dsp_peak_hold(post_peak, lv->peak_hold);
	for (int i = 0; i < MASTER_MIX_MAX_TRACKS; i++)
		lv->track_peaks[i] = mix->track_peaks_pending[i];
	pthread_mutex_unlock(&mix->levels_mutex);

	/* Play the mastered bus back on the selected device (if any). The
	 * resampling happens inside the output; the gain above is already
	 * applied. This runs on the OBS audio thread, like the reference
	 * implementation. */
	if (mix->output) {
		struct obs_audio_data ad;
		memset(&ad, 0, sizeof(ad));
		for (int c = 0; c < channels; c++)
			ad.data[c] =
				(uint8_t *)(mix->bus + (size_t)c * frames);
		ad.frames = (uint32_t)frames;
		ad.timestamp = mix->last_timestamp;
		master_mix_output_audio(mix->output, &ad);
	}

	/* Feed the mastered bus into OBS as an internal (private) source.
	 * OBS resamples and remixes it, so it can be monitored (Settings >
	 * Audio). The private source has zero track routing, so it can never
	 * re-enter the sum it is made of (no feedback loop). */
	if (mix->source) {
		struct obs_source_audio oa;
		memset(&oa, 0, sizeof(oa));
		for (int c = 0; c < channels; c++)
			oa.data[c] =
				(const uint8_t *)(mix->bus + (size_t)c * frames);
		oa.frames = (uint32_t)frames;
		oa.speakers = mix->speakers;
		oa.format = mix->format;
		oa.samples_per_sec = mix->sample_rate;
		/* The block has to be stamped for the *next* audio cycle, the
		 * first one that can render it, plus a fixed lead - see the
		 * long explanation in master-mix-ts.h. Getting this wrong makes
		 * OBS call add_audio_buffering() on every cycle ("adding 0
		 * milliseconds of audio buffering (source: Master)"). */
		oa.timestamp = master_mix_ts_source_timestamp(
			mix->last_timestamp, frames, mix->sample_rate);
		obs_source_output_audio(mix->source, &oa);
	}

	mix->received = 0;
}

static void on_mix_audio(void *param, size_t mix_idx, struct audio_data *data)
{
	struct master_mix *mix = param;

	if (mix_idx >= MASTER_MIX_MAX_TRACKS)
		return;

	const size_t frames = data->frames < mix->mix_frames
				      ? data->frames
				      : mix->mix_frames;
	const int channels = mix->channels;

	mix->last_frames = frames;
	/* OBS invokes every connected mix callback once per audio cycle and
	 * passes the very same block timestamp to all of them. Only a new
	 * timestamp starts a new cycle - counting callbacks here would make
	 * the stale-mix guard below fire inside one cycle and finalise (and
	 * submit) the same block several times. */
	if (data->timestamp != mix->last_timestamp)
		mix->cycle++;
	mix->seen_cycle[mix_idx] = mix->cycle;
	mix->last_timestamp = data->timestamp;

	float *dst = mix->mix_buffers[mix_idx];
	const float peak = master_mix_dsp_capture(
		dst, (const float *const *)data->data, channels, frames);
	mix->track_peaks_pending[mix_idx] = peak;

	mix->received |= (1u << mix_idx);

	/* Guard: if a mix callback stops firing (should not happen), do not
	 * stall the bus forever - treat stale mixes as silent. */
	if (mix->received != mix->expected_mask) {
		for (size_t i = 0; i < MASTER_MIX_MAX_TRACKS; i++) {
			if (mix->received & (1u << i))
				continue;
			if (mix->cycle - mix->seen_cycle[i] >= 2)
				mix->received |= (1u << i);
		}
	}

	if (mix->received == mix->expected_mask)
		finalise_master(mix);
}

/* ---------------------------------------------------------------------- */
/* Trim All Sources                                                        */
/* ---------------------------------------------------------------------- */

struct trim_entry {
	obs_source_t *source;
	float base_volume;
};

static struct trim_entry *trim_find(struct master_mix *mix,
				    obs_source_t *source)
{
	for (size_t i = 0; i < mix->trim_count; i++)
		if (mix->trim_entries[i].source == source)
			return &mix->trim_entries[i];
	return NULL;
}

/* Fired whenever a source's volume changes (synchronously, also from our
 * own obs_source_set_volume calls - which are guarded by trim_updating).
 * Keeps the base volume in sync so the user's individual faders stay the
 * source of truth. */
static void trim_on_volume(void *param, calldata_t *cd)
{
	struct master_mix *mix = param;
	if (mix->trim_updating)
		return;

	obs_source_t *source = calldata_ptr(cd, "source");
	struct trim_entry *entry = trim_find(mix, source);
	if (!entry)
		return;

	const float volume = (float)calldata_float(cd, "volume");
	if (mix->gain > 0.0f)
		entry->base_volume = volume / mix->gain;
	else
		entry->base_volume = volume;
}

/* Fired right before a source is freed; drop the entry (the source's
 * signal handlers die with it). Never touch the source here. */
static void trim_on_destroy(void *param, calldata_t *cd)
{
	struct master_mix *mix = param;
	obs_source_t *source = calldata_ptr(cd, "source");
	for (size_t i = 0; i < mix->trim_count; i++) {
		if (mix->trim_entries[i].source != source)
			continue;
		memmove(&mix->trim_entries[i], &mix->trim_entries[i + 1],
			(mix->trim_count - i - 1) * sizeof(struct trim_entry));
		mix->trim_count--;
		break;
	}
}

static bool trim_source_eligible(obs_source_t *source)
{
	if (!source || obs_source_removed(source))
		return false;
	if ((obs_source_get_output_flags(source) & OBS_SOURCE_AUDIO) == 0)
		return false;
	/* Only sources that actually reach an output track belong to the
	 * real mix (this also excludes our own bus source, which has
	 * mixers = 0). */
	return obs_source_get_audio_mixers(source) != 0;
}

static void trim_apply_volume(struct master_mix *mix,
			      struct trim_entry *entry)
{
	const float volume = entry->base_volume * mix->gain;
	mix->trim_updating = true;
	obs_source_set_volume(entry->source, volume);
	mix->trim_updating = false;
}

static void trim_ensure_cap(struct master_mix *mix, size_t need)
{
	if (mix->trim_cap >= need)
		return;
	size_t cap = mix->trim_cap ? mix->trim_cap : 8;
	while (cap < need)
		cap *= 2;
	mix->trim_entries =
		brealloc(mix->trim_entries, cap * sizeof(struct trim_entry));
	mix->trim_cap = cap;
}

static bool trim_enum_cb(void *param, obs_source_t *source)
{
	struct master_mix *mix = param;
	if (trim_find(mix, source))
		return true;

	if (!trim_source_eligible(source))
		return true;

	trim_ensure_cap(mix, mix->trim_count + 1);
	struct trim_entry *entry = &mix->trim_entries[mix->trim_count++];
	memset(entry, 0, sizeof(*entry));
	entry->source = source;
	entry->base_volume = obs_source_get_volume(source);

	signal_handler_t *sh = obs_source_get_signal_handler(source);
	if (sh) {
		signal_handler_connect(sh, "volume", trim_on_volume, mix);
		signal_handler_connect(sh, "destroy", trim_on_destroy, mix);
	}

	/* Bring a newly discovered source in line with the current trim.
	 * (At enable time base_volume was captured before this, so the
	 * first application is the trim taking effect.) */
	if (!close_float(mix->gain, 1.0f, 0.0001f))
		trim_apply_volume(mix, entry);
	return true;
}

/* Adds new sources and drops entries whose source vanished or lost its
 * track routing. Called at most once per second from the UI thread. */
static void trim_sync_sources(struct master_mix *mix)
{
	for (size_t i = mix->trim_count; i > 0; i--) {
		struct trim_entry *entry = &mix->trim_entries[i - 1];
		if (trim_source_eligible(entry->source))
			continue;
		/* Source gone or no longer routed: drop the entry. */
		signal_handler_t *sh =
			obs_source_get_signal_handler(entry->source);
		if (sh) {
			signal_handler_disconnect(sh, "volume", trim_on_volume,
						  mix);
			signal_handler_disconnect(sh, "destroy", trim_on_destroy,
						  mix);
		}
		memmove(&mix->trim_entries[i - 1], &mix->trim_entries[i],
			(mix->trim_count - i) * sizeof(struct trim_entry));
		mix->trim_count--;
	}

	obs_enum_sources(trim_enum_cb, mix);
}

static void trim_sync_if_due(struct master_mix *mix)
{
	if (!mix->trim_mode)
		return;
	const uint64_t now = os_gettime_ns();
	if (mix->last_trim_sync &&
	    now - mix->last_trim_sync < 1000000000ULL)
		return;
	mix->last_trim_sync = now;
	trim_sync_sources(mix);
}

static void trim_clear(struct master_mix *mix)
{
	for (size_t i = mix->trim_count; i > 0; i--) {
		struct trim_entry *entry = &mix->trim_entries[i - 1];
		signal_handler_t *sh =
			obs_source_get_signal_handler(entry->source);
		if (sh) {
			signal_handler_disconnect(sh, "volume", trim_on_volume,
						  mix);
			signal_handler_disconnect(sh, "destroy", trim_on_destroy,
						  mix);
		}
	}
	mix->trim_count = 0;
	mix->last_trim_sync = 0;
}

/* ---------------------------------------------------------------------- */
/* Public API                                                              */
/* ---------------------------------------------------------------------- */

bool master_mix_init(void)
{
	struct master_mix *mix = &g_mix;
	memset(mix, 0, sizeof(*mix));

	struct obs_audio_info ai;
	if (!obs_get_audio_info(&ai)) {
		blog(LOG_ERROR, "[Master Audio Mix] failed to get audio info");
		return false;
	}

	mix->sample_rate = ai.samples_per_sec;
	mix->speakers = ai.speakers;
	mix->format = AUDIO_FORMAT_FLOAT_PLANAR;
	mix->channels = (int)get_audio_channels(ai.speakers);
	mix->mix_frames = AUDIO_OUTPUT_FRAMES;
	mix->gain = 1.0f;
	mix->expected_mask = (1u << MASTER_MIX_MAX_TRACKS) - 1;

	if (mix->channels <= 0 || mix->channels > MAX_AUDIO_CHANNELS) {
		blog(LOG_ERROR, "[Master Audio Mix] unsupported speaker layout");
		return false;
	}

	pthread_mutex_init_value(&mix->ctrl_mutex);
	pthread_mutex_init_value(&mix->levels_mutex);
	if (pthread_mutex_init(&mix->ctrl_mutex, NULL) != 0 ||
	    pthread_mutex_init(&mix->levels_mutex, NULL) != 0) {
		blog(LOG_ERROR, "[Master Audio Mix] failed to init mutexes");
		return false;
	}

	const size_t frames = mix->mix_frames;
	for (int i = 0; i < MASTER_MIX_MAX_TRACKS; i++)
		mix->mix_buffers[i] =
			bzalloc((size_t)mix->channels * frames * sizeof(float));
	mix->bus = bzalloc((size_t)mix->channels * frames * sizeof(float));

	/* Create the bus source. The source type must already be registered.
	 * It is private: it must live for the whole session and never be part
	 * of a scene collection. A non-private global source would trip OBS'
	 * source-leak detection when a scene collection is loaded
	 * ("Not all sources were cleared when clearing scene data"), which
	 * makes OBS show a "SourceLeak" error and quit before
	 * FINISHED_LOADING fires. Private sources stay in the audio render
	 * tree (and keep monitoring working) but are invisible to
	 * obs_enum_sources and to the scene/save logic. */
	mix->source = obs_source_create_private(
		"master_audio_mix_source",
		obs_module_text("MasterAudioMix.SourceName"), NULL);
	if (!mix->source) {
		blog(LOG_ERROR,
		     "[Master Audio Mix] failed to create bus source");
		master_mix_shutdown();
		return false;
	}

	/* Never route the bus into the tracks we are summing (that would
	 * create a feedback loop). Monitoring stays available. */
	obs_source_set_audio_mixers(mix->source, 0);

	/* Force audio processing even though the source is not in any scene,
	 * so monitoring works out of the box. */
	obs_source_set_audio_active(mix->source, true);

	/* Capture the six output track mixes as float planar at the mix
	 * rate. allow_clipping keeps values above 0 dBFS so the meter can
	 * report real clipping instead of a clamped signal. */
	struct audio_convert_info conv;
	memset(&conv, 0, sizeof(conv));
	conv.samples_per_sec = mix->sample_rate;
	conv.format = mix->format;
	conv.speakers = mix->speakers;
	conv.allow_clipping = true;

	for (size_t i = 0; i < MASTER_MIX_MAX_TRACKS; i++)
		obs_add_raw_audio_callback(i, &conv, on_mix_audio, mix);

	mix->active = true;
	blog(LOG_INFO,
	     "[Master Audio Mix] initialised: %u Hz, %d channel(s), "
	     "%d track(s)",
	     mix->sample_rate, mix->channels, MASTER_MIX_MAX_TRACKS);
	return true;
}

void master_mix_shutdown(void)
{
	struct master_mix *mix = &g_mix;
	if (!mix->active)
		return;
	mix->active = false;

	/* Release trim entries (no restore at shutdown). */
	trim_clear(mix);
	bfree(mix->trim_entries);
	mix->trim_entries = NULL;
	mix->trim_count = mix->trim_cap = 0;

	/* Detach from the audio output before freeing anything, so no
	 * callback can touch the buffers we are about to release. */
	for (size_t i = 0; i < MASTER_MIX_MAX_TRACKS; i++)
		obs_remove_raw_audio_callback(i, on_mix_audio, mix);

	if (mix->output) {
		master_mix_output_destroy(mix->output);
		mix->output = NULL;
	}
	bfree(mix->output_device_id);
	mix->output_device_id = NULL;

	if (mix->source) {
		obs_source_set_audio_active(mix->source, false);
		obs_source_release(mix->source);
		mix->source = NULL;
	}

	for (int i = 0; i < MASTER_MIX_MAX_TRACKS; i++) {
		bfree(mix->mix_buffers[i]);
		mix->mix_buffers[i] = NULL;
	}
	bfree(mix->bus);
	mix->bus = NULL;

	pthread_mutex_destroy(&mix->ctrl_mutex);
	pthread_mutex_destroy(&mix->levels_mutex);

	/* g_profile_path is kept: the frontend EXIT event saves the settings
	 * before the module unloads, which frees it via
	 * master_mix_free_settings(). */
}

void master_mix_set_gain(float gain)
{
	struct master_mix *mix = &g_mix;
	if (!mix->active)
		return;
	if (gain < 0.0f)
		gain = 0.0f;
	if (gain > 1.5f)
		gain = 1.5f;
	pthread_mutex_lock(&mix->ctrl_mutex);
	mix->gain = gain;
	pthread_mutex_unlock(&mix->ctrl_mutex);

	/* In trim mode the fader drives every source. */
	if (mix->trim_mode)
		trim_sync_sources(mix); /* picks up new sources too */
}

float master_mix_get_gain(void)
{
	struct master_mix *mix = &g_mix;
	float gain = 1.0f;
	pthread_mutex_lock(&mix->ctrl_mutex);
	gain = mix->gain;
	pthread_mutex_unlock(&mix->ctrl_mutex);
	return gain;
}

void master_mix_set_muted(bool muted)
{
	struct master_mix *mix = &g_mix;
	if (!mix->active)
		return;
	pthread_mutex_lock(&mix->ctrl_mutex);
	mix->muted = muted;
	pthread_mutex_unlock(&mix->ctrl_mutex);
}

bool master_mix_get_muted(void)
{
	struct master_mix *mix = &g_mix;
	bool muted = false;
	pthread_mutex_lock(&mix->ctrl_mutex);
	muted = mix->muted;
	pthread_mutex_unlock(&mix->ctrl_mutex);
	return muted;
}

void master_mix_set_monitoring(bool enabled)
{
	struct master_mix *mix = &g_mix;
	if (!mix->active || !mix->source)
		return;
	mix->monitoring = enabled;
#if LIBOBS_API_MAJOR_VER >= 33
	/* OBS 33 replaced the monitoring_type tri-state with a plain bool;
	 * the old setter is deprecated there. Our source never monitors and
	 * outputs at the same time, so MONITOR_ONLY maps to enabled = true. */
	obs_source_set_monitoring_enabled(mix->source, enabled);
#else
	obs_source_set_monitoring_type(
		mix->source, enabled ? OBS_MONITORING_TYPE_MONITOR_ONLY
				     : OBS_MONITORING_TYPE_NONE);
#endif
}

bool master_mix_get_monitoring(void)
{
	struct master_mix *mix = &g_mix;
	return mix->monitoring;
}

void master_mix_reset_peak_hold(void)
{
	struct master_mix *mix = &g_mix;
	pthread_mutex_lock(&mix->levels_mutex);
	mix->levels.peak_hold = 0.0f;
	pthread_mutex_unlock(&mix->levels_mutex);
}

void master_mix_set_output_device(const char *device_id)
{
	struct master_mix *mix = &g_mix;
	if (!mix->active)
		return;

	const char *want = device_id ? device_id : "";
	const char *have = mix->output_device_id ? mix->output_device_id : "";
	if (strcmp(want, have) == 0)
		return;

	bfree(mix->output_device_id);
	mix->output_device_id = bstrdup(want);

	master_mix_output_destroy(mix->output);
	mix->output = NULL;

	if (strlen(want)) {
		mix->output = master_mix_output_create(want);
		if (!mix->output) {
			blog(LOG_WARNING,
			     "[Master Audio Mix] failed to create device "
			     "output for '%s'",
			     want);
		}
	}
}

const char *master_mix_get_output_device(void)
{
	struct master_mix *mix = &g_mix;
	return mix->output_device_id ? mix->output_device_id : "";
}

void master_mix_set_trim_mode(bool enabled)
{
	struct master_mix *mix = &g_mix;
	if (!mix->active || mix->trim_mode == enabled)
		return;
	mix->trim_mode = enabled;

	if (enabled) {
		/* Capture the current volumes as bases and let the fader take
		 * effect (trim_enum_cb applies base * gain on add). */
		trim_sync_sources(mix);
		blog(LOG_INFO,
		     "[Master Audio Mix] trim all sources enabled "
		     "(%d source(s), gain %.2f)",
		     (int)mix->trim_count, mix->gain);
	} else {
		/* Undo the trim: restore each source to its base volume, then
		 * drop the entries. */
		mix->trim_updating = true;
		for (size_t i = 0; i < mix->trim_count; i++)
			obs_source_set_volume(mix->trim_entries[i].source,
					      mix->trim_entries[i].base_volume);
		mix->trim_updating = false;
		trim_clear(mix);
		blog(LOG_INFO,
		     "[Master Audio Mix] trim all sources disabled "
		     "(volumes restored)");
	}
}

bool master_mix_get_trim_mode(void)
{
	return g_mix.trim_mode;
}

bool master_mix_has_source(void)
{
	return g_mix.source != NULL;
}

void master_mix_get_levels(struct master_mix_levels *out)
{
	struct master_mix *mix = &g_mix;
	if (!out)
		return;

	/* Called ~30 Hz from the dock; keep the trim source list in sync
	 * at ~1 Hz (UI thread only). */
	trim_sync_if_due(mix);

	pthread_mutex_lock(&mix->levels_mutex);
	*out = mix->levels;
	pthread_mutex_unlock(&mix->levels_mutex);
}

/* ---------------------------------------------------------------------- */
/* Settings persistence (per OBS profile)                                  */
/* ---------------------------------------------------------------------- */

/* Builds "<dir>/master-audio-mix.json" (dir has no trailing slash). */
static char *settings_file_path(const char *dir)
{
	if (!dir || !*dir)
		return NULL;

	struct dstr path = {0};
	dstr_copy(&path, dir);
	dstr_cat_ch(&path, '/');
	dstr_cat(&path, MASTER_MIX_SETTINGS_FILE);
	return path.array;
}

/* Returns the current profile directory, or NULL if the frontend does not
 * provide one. On success the previous g_profile_path is replaced. */
static char *settings_update_profile_path(void)
{
	char *path = obs_frontend_get_current_profile_path();
	if (!path || !*path) {
		bfree(path);
		return NULL;
	}

	bfree(g_profile_path);
	g_profile_path = bstrdup(path);
	bfree(path);
	return g_profile_path;
}

void master_mix_save_settings(void)
{
	struct master_mix *mix = &g_mix;
	if (!mix->active)
		return;

	/* If we have never recorded a profile path (e.g. no profile event
	 * fired yet), resolve it now. */
	if (!g_profile_path)
		settings_update_profile_path();
	if (!g_profile_path)
		return;

	char *file = settings_file_path(g_profile_path);
	if (!file)
		return;

	obs_data_t *data = obs_data_create();

	pthread_mutex_lock(&mix->ctrl_mutex);
	obs_data_set_double(data, "gain", (double)mix->gain);
	obs_data_set_bool(data, "muted", mix->muted);
	pthread_mutex_unlock(&mix->ctrl_mutex);

	obs_data_set_bool(data, "monitoring", mix->monitoring);
	obs_data_set_string(data, "output_device",
			    mix->output_device_id ? mix->output_device_id : "");

	if (!obs_data_save_json_safe(data, file, "tmp", "bak")) {
		blog(LOG_WARNING,
		     "[Master Audio Mix] failed to save settings to '%s'",
		     file);
	}

	obs_data_release(data);
	bfree(file);
}

void master_mix_load_settings(void)
{
	struct master_mix *mix = &g_mix;
	if (!mix->active)
		return;

	if (!settings_update_profile_path())
		return;

	char *file = settings_file_path(g_profile_path);
	if (!file)
		return;

	/* Defaults, overlaid with whatever the profile file contains. */
	obs_data_t *data = obs_data_create();
	obs_data_set_double(data, "gain", 1.0);
	obs_data_set_bool(data, "muted", false);
	obs_data_set_bool(data, "monitoring", false);
	obs_data_set_string(data, "output_device", "");

	obs_data_t *saved = obs_data_create_from_json_file_safe(file, "bak");
	if (saved) {
		obs_data_apply(data, saved);
		obs_data_release(saved);
	}
	bfree(file);

	const float gain = (float)obs_data_get_double(data, "gain");
	const bool muted = obs_data_get_bool(data, "muted");
	const bool monitoring = obs_data_get_bool(data, "monitoring");
	const char *device = obs_data_get_string(data, "output_device");

	master_mix_set_gain(gain);
	master_mix_set_muted(muted);
	master_mix_set_monitoring(monitoring);
	master_mix_set_output_device(device && *device ? device : "");

	blog(LOG_INFO,
	     "[Master Audio Mix] settings restored for profile '%s' "
	     "(gain %.2f, muted %s, monitoring %s, device '%s')",
	     g_profile_path, (double)gain, muted ? "yes" : "no",
	     monitoring ? "yes" : "no", device ? device : "");

	obs_data_release(data);
}

void master_mix_free_settings(void)
{
	bfree(g_profile_path);
	g_profile_path = NULL;
}
