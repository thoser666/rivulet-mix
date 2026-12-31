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

#include <obs-module.h>
#include <obs-frontend-api.h>
#include <callback/calldata.h>
#include <util/config-file.h>
#include <util/dstr.h>
#include <util/platform.h>
#include <util/threading.h>

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "master-mix.h"
#include "master-mix-compress.h"
#include "master-mix-cycle.h"
#include "master-mix-device.h"
#include "master-mix-dsp.h"
#include "master-mix-duck.h"
#include "master-mix-loudness.h"
#include "master-mix-output.h"
#include "master-mix-preset.h"
#include "master-mix-recorder.h"
#include "master-mix-stream.h"
#include "master-mix-track.h"
#include "master-mix-trim.h"
#include "master-mix-ts.h"

/* Internal state */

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
	/* Measurement-only stream (encoder) mix, planar float, preallocated. */
	float *stream_bus;

	/* Audio-thread bookkeeping. The audio output calls every connected
	 * mix callback once per cycle; we sum all six mixes per cycle and
	 * finalise when the last one arrived - or was declared silent,
	 * see master-mix-cycle.h. */
	struct master_mix_cycle cycles;
	float track_peaks_pending[MASTER_MIX_MAX_TRACKS];

	/* Control state (UI thread writes, audio thread reads). */
	pthread_mutex_t ctrl_mutex;
	/* Serialises use of the output objects (audio thread) with swapping and
	 * destroying them (UI thread). See "Direct device output ownership". */
	pthread_mutex_t outputs_mutex;
	float gain;
	/* Monitor volume: a playback-only stage behind the limiter and behind
	 * the level snapshot (see master_mix_set_monitor_gain). */
	float monitor_gain;
	bool muted;
	bool monitoring;

	/* Master limiter (see master_mix_set_limiter). The switch is read
	 * under ctrl_mutex with the other control state; the gain envelope in
	 * limiter is owned by the audio thread. */
	bool limiter_enabled;
	struct master_mix_limiter limiter;
	float limiter_threshold_db;
	float limiter_release_ms;
	/* Audio-thread cache: when the requested parameters differ, the
	 * limiter is re-initialised at the start of the block. */
	float limiter_applied_threshold_db;
	float limiter_applied_release_ms;

	/* Optional master compressor, before the limiter. */
	bool compressor_enabled;
	float compressor_threshold_db;
	float compressor_ratio;
	float compressor_attack_ms;
	float compressor_release_ms;
	struct master_mix_compressor compressor;
	bool compressor_applied;
	float compressor_applied_threshold_db;
	float compressor_applied_ratio;
	float compressor_applied_attack_ms;
	float compressor_applied_release_ms;

	/* Auto-ducking: target track is lowered while the trigger track is
	 * above the threshold, in the plugin bus only. */
	bool ducking_enabled;
	int duck_trigger_track;
	int duck_target_track;
	float duck_amount_db;
	struct master_mix_duck duck;
	bool duck_applied;
	float duck_applied_amount_db;

	/* Optional parametric master EQ, before the compressor and limiter. */
	bool eq_enabled;
	bool eq_band_enabled[MASTER_MIX_EQ_BANDS];
	float eq_band_frequency_hz[MASTER_MIX_EQ_BANDS];
	float eq_band_gain_db[MASTER_MIX_EQ_BANDS];
	float eq_band_q[MASTER_MIX_EQ_BANDS];
	struct master_mix_eq eq;
	bool eq_applied;
	unsigned eq_applied_sample_rate;
	bool eq_applied_enabled[MASTER_MIX_EQ_BANDS];
	float eq_applied_frequency_hz[MASTER_MIX_EQ_BANDS];
	float eq_applied_gain_db[MASTER_MIX_EQ_BANDS];
	float eq_applied_q[MASTER_MIX_EQ_BANDS];

	/* Per-track faders and mute (plugin bus; see master-mix-track.h). */
	float track_gain[MASTER_MIX_MAX_TRACKS];
	bool track_muted[MASTER_MIX_MAX_TRACKS];

	/* Stream mix guard selection. The config is UI-thread state; the
	 * effective masks below are read by the audio thread under
	 * ctrl_mutex and never change any audio path. */
	bool stream_auto;
	unsigned stream_manual_mask;
	struct master_mix_stream_routing stream_obs;
	uint64_t stream_routing_checked;
	unsigned stream_mask;
	unsigned stream_record_mask;
	bool stream_from_obs;
	bool stream_record_differs;

	/* Audio-thread gain ramps (de-zippering): master gain/mute, monitor
	 * volume and the six track faders/mutes. */
	struct master_mix_ramp master_ramp;
	struct master_mix_ramp monitor_ramp;
	struct master_mix_ramp track_ramps[MASTER_MIX_MAX_TRACKS];
	/* The next block snaps the ramps to the restored controls instead of
	 * fading (first block after init or profile load). ctrl_mutex. */
	bool ramp_snap;

	/* Loudness/peak meter (audio-thread state) and the dock's readout
	 * mode (0 peak, 1 RMS, 2 short LUFS). The stream mix has its own
	 * preallocated meter, so measuring it never touches the master
	 * meter or its windows. */
	struct master_mix_loudness_meter loudness;
	struct master_mix_loudness_meter stream_loudness;
	int meter_mode;

	/* Extra per-track monitor outputs. The config array is UI-thread
	 * only; the audio thread sees the slots under ctrl_mutex. */
	size_t monitor_output_count;
	struct master_mix_monitor_output
		monitor_outputs[MASTER_MIX_MAX_MONITOR_OUTPUTS];
	struct master_mix_send_slot {
		struct master_mix_output *output;
		int track;
		float gain;
	} send_slots[MASTER_MIX_MAX_MONITOR_OUTPUTS];
	float *send_buffers[MASTER_MIX_MAX_MONITOR_OUTPUTS];
	bool send_retry[MASTER_MIX_MAX_MONITOR_OUTPUTS];
	bool send_failure_reported[MASTER_MIX_MAX_MONITOR_OUTPUTS];
	uint64_t send_checked[MASTER_MIX_MAX_MONITOR_OUTPUTS];

	/* Mixer presets and the control-change counter the dock polls. */
	struct master_mix_presets presets;
	int preset_cursor;
	unsigned revision;

	/* Level snapshot (audio thread writes, UI thread reads). */
	pthread_mutex_t levels_mutex;
	struct master_mix_levels levels;

	/* Direct device output (Audio Monitor architecture) and the
	 * plugin-owned bus source (OBS monitoring / routing path). */
	struct master_mix_output *output;
	char *output_device_id;
	/* Set while output_device_id names a device that is not connected: the
	 * id stays selected (and persisted) and the output is opened as soon as
	 * the device shows up again (see output_device_retry). UI thread only,
	 * like output_device_id. */
	bool output_device_pending;
	/* Set while the selected device is there but could not be opened
	 * (busy, or a format the backend refuses): the selection is kept and
	 * the open is repeated with a growing delay (see output_device_retry).
	 * UI thread only. */
	bool output_device_open_retry;
	/* Failures since that retry was scheduled, 0-based index into
	 * master_mix_device_open_retry_delay_ns(). */
	unsigned output_device_open_attempts;
	/* True once the current open failure is in the status line. The retries
	 * must not report it again: the dock keeps a message until the user
	 * dismisses it, and one that was dismissed is gone for good - only a
	 * new state (lost -> failed, missing -> failed, ...) is news. UI thread
	 * only. */
	bool output_device_failure_reported;
	/* Time of the last look at the device list for a pending selection. */
	uint64_t output_device_checked;
	/* Monitoring loop check (UI thread only): whether a Desktop Audio
	 * source records a device the bus plays on, found on the module's
	 * timer so the OBS log gets a warning line even with the dock closed. */
	struct master_mix_monitor_loop loop;
	uint64_t loop_checked_ns;
	bool loop_logged;
	/* Cached default endpoint the loop comparison resolved, for a side
	 * that is set to "default". A failed resolution is cached as well
	 * (attempted stays true with loop_default_id NULL), so an audio server
	 * that is not answering is not asked again every second. */
	char *loop_default_id;
	uint64_t loop_default_checked_ns;
	bool loop_default_attempted;
	obs_source_t *source;

	/* "Trim All Sources" mode: scales every routed source's volume by
	 * the master gain, tracking per-source base volumes. Only touched
	 * from the UI thread (dock callbacks + periodic sync). */
	bool trim_mode;
	struct master_mix_trim trim;
	bool trim_updating;
	uint64_t last_trim_sync;

	/* Persisted pre-trim volumes (see master-mix-trim.h). Kept
	 * separately from the live entries because those vanish when OBS
	 * releases the sources at shutdown, while the journal is still
	 * needed for the repair on the next start. */
	struct master_mix_trim_journal journal;
	bool journal_dirty;

	/* Bus recorder. recorder is read by the audio thread under
	 * outputs_mutex and swapped by the UI thread under the same lock; the
	 * writer thread owns the file I/O. record_dir and record_format are
	 * UI-thread only and persisted per profile. */
	struct master_mix_recorder *recorder;
	/** Active recording file (UI thread only; updated on start and when the
	 *  writer splits to a new file). */
	char record_path[MASTER_MIX_RECORDER_PATH_MAX];
	char *record_dir;
	int record_format;
};

static struct master_mix g_mix;

/* Profile directory the settings are (or will be) stored in. Only touched
 * from the UI thread. Kept across init/shutdown so a profile switch can
 * flush the previous profile before loading the new one. */
static char *g_profile_path = NULL;

/* The trim journal repair only runs on the first settings load of a session:
 * it fixes the scene file left behind by the *previous* session, and
 * re-applying it on a later profile switch would overwrite volumes the user
 * has changed since. */
static bool g_journal_repair_pending = true;

/* Recorder housekeeping lives further down with the public recorder API. */
static void recorder_poll(struct master_mix *mix);
static void recorder_shutdown(struct master_mix *mix);

#define MASTER_MIX_SETTINGS_FILE "master-audio-mix.json"

/* Dock status line
 *
 * Failures on the UI thread (a device that cannot be opened, settings that
 * cannot be written, a journal entry that could not be repaired) used to end
 * up in the OBS log only. They are also published as one line here, which the
 * dock polls with the meters. The topic remembers where the current message
 * came from, so a later success can clear exactly that error instead of
 * hiding an unrelated one. */

enum status_topic {
	STATUS_TOPIC_NONE = 0,
	STATUS_TOPIC_SAVE,
	STATUS_TOPIC_DEVICE,
	STATUS_TOPIC_TRIM,
	STATUS_TOPIC_RECORDER,
};

static pthread_mutex_t g_status_mutex = PTHREAD_MUTEX_INITIALIZER;
static struct master_mix_status g_status;
static enum status_topic g_status_topic = STATUS_TOPIC_NONE;

/* Updates the path in an already visible recording message after the writer
 * split the recording. Other messages (warnings, errors) are left alone; the
 * dock reads the active path from master_mix_get_record_path() as well. */
static void status_update_recorder_path(const char *path)
{
	pthread_mutex_lock(&g_status_mutex);
	if (g_status_topic == STATUS_TOPIC_RECORDER &&
	    g_status.message == MASTER_MIX_STATUS_MESSAGE_RECORDER_ACTIVE) {
		size_t len = strlen(path);
		if (len >= sizeof(g_status.detail))
			len = sizeof(g_status.detail) - 1;
		memcpy(g_status.detail, path, len);
		g_status.detail[len] = '\0';
	}
	pthread_mutex_unlock(&g_status_mutex);
}

/* Drops the current message when it belongs to @p topic. */
static void status_clear_topic(enum status_topic topic)
{
	pthread_mutex_lock(&g_status_mutex);
	if (g_status_topic == topic) {
		g_status.message = MASTER_MIX_STATUS_MESSAGE_NONE;
		g_status.detail[0] = '\0';
		memset(g_status.values, 0, sizeof(g_status.values));
		g_status_topic = STATUS_TOPIC_NONE;
	}
	pthread_mutex_unlock(&g_status_mutex);
}

/* Publishes a message. The buffers are fixed size on purpose: this runs on the
 * UI thread at arbitrary points (including inside OBS' own signal emission),
 * where an allocation could fail at the worst moment.
 *
 * Only ids and arguments are stored, never a sentence - the dock formats them
 * in the active UI language (see statusMessageText() in master-mix-dock.cpp). */
static void report_status(enum master_mix_status_kind kind,
			  enum status_topic topic,
			  enum master_mix_status_message message,
			  const char *detail, const int *values,
			  size_t value_count)
{
	pthread_mutex_lock(&g_status_mutex);
	g_status.kind = kind;
	g_status.message = message;
	if (detail && *detail) {
		/* Explicit truncation: detail can be a full recorder path. */
		size_t len = strlen(detail);
		if (len >= sizeof(g_status.detail))
			len = sizeof(g_status.detail) - 1;
		memcpy(g_status.detail, detail, len);
		g_status.detail[len] = '\0';
	} else {
		g_status.detail[0] = '\0';
	}
	memset(g_status.values, 0, sizeof(g_status.values));
	if (values) {
		if (value_count > MASTER_MIX_STATUS_VALUES_MAX)
			value_count = MASTER_MIX_STATUS_VALUES_MAX;
		memcpy(g_status.values, values,
		       value_count * sizeof(g_status.values[0]));
	}
	g_status_topic = topic;
	pthread_mutex_unlock(&g_status_mutex);
}

/* Direct device output ownership
 *
 * The UI thread selects (and therefore replaces) outputs, the audio thread
 * is the only one that writes to them. Tearing an output down while the
 * audio thread is inside master_mix_output_audio() would be a use-after-free
 * - and would stop a WASAPI client or disconnect a PulseAudio stream under
 * an active write. It must also not happen on the audio thread itself:
 * closing a device can block.
 *
 * outputs_mutex draws the line: the audio thread holds it while it uses the
 * output pointers (it never blocks beyond one block), and the UI thread holds
 * it while it swaps a pointer and waits for that block to finish. The old
 * output is destroyed on the UI thread after the lock is released, when no
 * audio block can still be using it. Every replacement happens on the UI
 * thread; shutdown runs after the raw callbacks are detached. */

/* Stream mix routing
 *
 * The effective masks live under ctrl_mutex. stream_apply_routing_locked
 * resolves auto vs. manual: auto uses the last OBS routing when it could be
 * read, otherwise all six tracks (the documented fallback); manual uses the
 * saved mask. Without OBS data the record selection falls back to the same
 * mask, so no false "record differs" hint is shown. */
static void stream_apply_routing_locked(struct master_mix *mix)
{
	unsigned stream_mask;
	unsigned record_mask;
	bool from_obs = false;
	bool differs = false;

	if (mix->stream_auto && mix->stream_obs.from_obs) {
		stream_mask = master_mix_stream_mask(
			mix->stream_obs.stream_mask);
		record_mask = master_mix_stream_mask(
			mix->stream_obs.record_mask);
		from_obs = true;
		differs = stream_mask != record_mask;
	} else if (mix->stream_auto) {
		stream_mask = MASTER_MIX_STREAM_MASK_ALL;
		record_mask = stream_mask;
	} else {
		stream_mask = master_mix_stream_mask(mix->stream_manual_mask);
		record_mask = stream_mask;
	}

	mix->stream_mask = stream_mask;
	mix->stream_record_mask = record_mask;
	mix->stream_from_obs = from_obs;
	mix->stream_record_differs = differs;
}

/* Re-reads OBS' stream/record track routing at most once a second (force
 * skips the throttle, e.g. after a profile load). UI thread only. */
static void stream_refresh_from_obs(struct master_mix *mix, bool force)
{
	const uint64_t now = os_gettime_ns();
	if (!force && mix->stream_routing_checked != 0 &&
	    now - mix->stream_routing_checked < 1000000000ULL)
		return;
	mix->stream_routing_checked = now;
	if (!mix->active || !mix->stream_auto)
		return;

	struct master_mix_stream_routing routing;
	memset(&routing, 0, sizeof(routing));
	config_t *config = obs_frontend_get_profile_config();
	if (config) {
		master_mix_stream_parse_obs(
			config_get_string(config, "Output", "Mode"),
			config_get_string(config, "AdvOut", "TrackIndex"),
			config_get_string(config, "AdvOut", "RecTracks"),
			config_get_string(config, "SimpleOutput", "RecTracks"),
			&routing);
	}

	bool changed = false;
	pthread_mutex_lock(&mix->ctrl_mutex);
	const unsigned old_stream = mix->stream_mask;
	const unsigned old_record = mix->stream_record_mask;
	const bool old_from_obs = mix->stream_from_obs;
	const bool old_differs = mix->stream_record_differs;
	mix->stream_obs = routing;
	stream_apply_routing_locked(mix);
	changed = old_stream != mix->stream_mask ||
		  old_record != mix->stream_record_mask ||
		  old_from_obs != mix->stream_from_obs ||
		  old_differs != mix->stream_record_differs;
	if (changed)
		mix->revision++;
	pthread_mutex_unlock(&mix->ctrl_mutex);
}

/* Audio thread */

static void finalise_master(struct master_mix *mix)
{
	const int channels = mix->channels;
	const size_t frames = mix->cycles.frames ? mix->cycles.frames
						: mix->mix_frames;

	/* Read control state and the output pointers once per block. In Trim
	 * All Sources mode the fader already acts on every source (the real
	 * mix), so the bus itself must not apply the gain again - the meter
	 * then shows the actual trimmed mix. outputs_mutex is held while the
	 * outputs are used: the UI thread takes it to swap a pointer and waits
	 * for this block, then destroys the old output outside the lock. */
	float gain;
	float monitor_gain;
	bool limiter_enabled;
	float limiter_threshold_db;
	float limiter_release_ms;
	bool compressor_enabled;
	float compressor_threshold_db;
	float compressor_ratio;
	float compressor_attack_ms;
	float compressor_release_ms;
	bool ducking_enabled;
	int duck_trigger;
	int duck_target;
	float duck_amount;
	bool eq_enabled;
	bool eq_band_enabled[MASTER_MIX_EQ_BANDS];
	float eq_band_frequency_hz[MASTER_MIX_EQ_BANDS];
	float eq_band_gain_db[MASTER_MIX_EQ_BANDS];
	float eq_band_q[MASTER_MIX_EQ_BANDS];
	float track_gain[MASTER_MIX_MAX_TRACKS];
	bool track_muted[MASTER_MIX_MAX_TRACKS];
	bool ramp_snap;
	unsigned stream_mask;
	unsigned stream_record_mask;
	bool stream_from_obs;
	bool stream_record_differs;
	struct master_mix_output *output;
	struct master_mix_recorder *recorder;
	struct master_mix_output *send_output[MASTER_MIX_MAX_MONITOR_OUTPUTS];
	int send_track[MASTER_MIX_MAX_MONITOR_OUTPUTS];
	float send_gain[MASTER_MIX_MAX_MONITOR_OUTPUTS];
	pthread_mutex_lock(&mix->outputs_mutex);
	pthread_mutex_lock(&mix->ctrl_mutex);
	gain = mix->muted ? 0.0f : (mix->trim_mode ? 1.0f : mix->gain);
	monitor_gain = mix->monitor_gain;
	limiter_enabled = mix->limiter_enabled;
	limiter_threshold_db = mix->limiter_threshold_db;
	limiter_release_ms = mix->limiter_release_ms;
	compressor_enabled = mix->compressor_enabled;
	compressor_threshold_db = mix->compressor_threshold_db;
	compressor_ratio = mix->compressor_ratio;
	compressor_attack_ms = mix->compressor_attack_ms;
	compressor_release_ms = mix->compressor_release_ms;
	ducking_enabled = mix->ducking_enabled;
	duck_trigger = mix->duck_trigger_track;
	duck_target = mix->duck_target_track;
	duck_amount = mix->duck_amount_db;
	eq_enabled = mix->eq_enabled;
	for (int i = 0; i < MASTER_MIX_EQ_BANDS; i++) {
		eq_band_enabled[i] = mix->eq_band_enabled[i];
		eq_band_frequency_hz[i] = mix->eq_band_frequency_hz[i];
		eq_band_gain_db[i] = mix->eq_band_gain_db[i];
		eq_band_q[i] = mix->eq_band_q[i];
	}
	for (int i = 0; i < MASTER_MIX_MAX_TRACKS; i++) {
		track_gain[i] = mix->track_gain[i];
		track_muted[i] = mix->track_muted[i];
	}
	ramp_snap = mix->ramp_snap;
	mix->ramp_snap = false;
	stream_mask = mix->stream_mask;
	stream_record_mask = mix->stream_record_mask;
	stream_from_obs = mix->stream_from_obs;
	stream_record_differs = mix->stream_record_differs;
	for (size_t i = 0; i < MASTER_MIX_MAX_MONITOR_OUTPUTS; i++) {
		send_output[i] = mix->send_slots[i].output;
		send_track[i] = mix->send_slots[i].track;
		send_gain[i] = mix->send_slots[i].gain;
	}
	output = mix->output;
	recorder = mix->recorder;
	pthread_mutex_unlock(&mix->ctrl_mutex);

	/* Per-track faders and mute act on the captured copies, so the master
	 * bus and the per-track monitor outputs follow them while OBS' own
	 * stream/record mix stays untouched. */
	unsigned char muted_bytes[MASTER_MIX_MAX_TRACKS];
	for (int i = 0; i < MASTER_MIX_MAX_TRACKS; i++)
		muted_bytes[i] = track_muted[i] ? 1 : 0;

	/* First block after init or profile load: start at the restored gains
	 * so nothing fades in at startup. Every other change ramps. */
	if (ramp_snap) {
		master_mix_ramp_reset(&mix->master_ramp, gain);
		master_mix_ramp_reset(&mix->monitor_ramp, monitor_gain);
		for (int i = 0; i < MASTER_MIX_MAX_TRACKS; i++) {
			const float tg = track_muted[i]
				? 0.0f
				: master_mix_track_gain_clamp(track_gain[i]);
			master_mix_ramp_reset(&mix->track_ramps[i], tg);
		}
	} else {
		master_mix_ramp_set_target(&mix->master_ramp, gain);
		master_mix_ramp_set_target(&mix->monitor_ramp, monitor_gain);
	}

	/* Stream mix guard: measure the raw sum of the OBS output tracks that
	 * the encoder receives, before the plugin's track faders, ducking,
	 * master gain and effects. Trim All Sources changes the OBS source
	 * volumes themselves, so the sum follows the trimmed sources; the
	 * master fader, limiter and compressor never move it. The buffer and
	 * meter are preallocated, so this is only a sum plus meter work. */
	master_mix_stream_sum_selected(mix->stream_bus, mix->mix_buffers,
				       MASTER_MIX_MAX_TRACKS, stream_mask,
				       channels, frames, NULL);
	struct master_mix_loudness_result stream_loudness;
	master_mix_loudness_process(&mix->stream_loudness, mix->stream_bus,
				    channels, frames, &stream_loudness);

	float track_peaks[MASTER_MIX_MAX_TRACKS] = {0};
	master_mix_track_apply_ramp(mix->mix_buffers, MASTER_MIX_MAX_TRACKS,
				    track_gain, muted_bytes,
				    mix->track_ramps, channels, frames,
				    track_peaks);

	/* Auto-ducking: envelope from the trigger track's post-fader peak,
	 * applied to the target track's buffer before the sum. */
	if (ducking_enabled) {
		if (!mix->duck_applied ||
		    mix->duck_applied_amount_db != duck_amount) {
			master_mix_duck_init(&mix->duck, duck_amount,
					     MASTER_MIX_DUCK_DEFAULT_ATTACK_MS,
					     MASTER_MIX_DUCK_DEFAULT_RELEASE_MS,
					     mix->sample_rate);
			mix->duck_applied = true;
			mix->duck_applied_amount_db = duck_amount;
		}
		const float trigger_peak =
			(duck_trigger >= 0 &&
			 duck_trigger < MASTER_MIX_MAX_TRACKS)
				? track_peaks[duck_trigger]
				: 0.0f;
		const float duck_gain = master_mix_duck_process(
			&mix->duck, trigger_peak, frames);
		if (duck_gain < 1.0f &&
		    duck_target >= 0 && duck_target < MASTER_MIX_MAX_TRACKS &&
		    mix->mix_buffers[duck_target]) {
			master_mix_dsp_apply_gain(mix->mix_buffers[duck_target],
						  channels, frames, duck_gain);
			track_peaks[duck_target] *= duck_gain;
		}
	} else if (mix->duck_applied) {
		master_mix_duck_reset(&mix->duck);
		mix->duck_applied = false;
	}

	float pre_peak = 0.0f;
	float post_peak = 0.0f;
	if (master_mix_ramp_active(&mix->master_ramp)) {
		/* Ramping: sum dry, then apply the smoothed gain per frame
		 * before the EQ, compressor and limiter see the bus. */
		float sum_post = 0.0f;
		master_mix_dsp_sum(mix->bus,
				   (const float *const *)mix->mix_buffers,
				   MASTER_MIX_MAX_TRACKS, channels, frames, 1.0f,
				   &pre_peak, &sum_post);
		(void)master_mix_ramp_apply(&mix->master_ramp, mix->bus,
					    channels, frames);
	} else {
		master_mix_dsp_sum(mix->bus,
				   (const float *const *)mix->mix_buffers,
				   MASTER_MIX_MAX_TRACKS, channels, frames,
				   mix->master_ramp.current, &pre_peak, &post_peak);
	}

	/* Optional parametric EQ, before the compressor and limiter. The
	 * coefficients are recomputed when a control or the sample rate changed;
	 * a changed setting resets the filter state, and a flat or disabled EQ
	 * leaves the bus untouched. */
	if (eq_enabled) {
		bool changed = !mix->eq_applied ||
			       mix->eq_applied_sample_rate != mix->sample_rate;
		for (int i = 0; i < MASTER_MIX_EQ_BANDS && !changed; i++) {
			changed = mix->eq_applied_enabled[i] !=
					  eq_band_enabled[i] ||
				  mix->eq_applied_frequency_hz[i] !=
					  eq_band_frequency_hz[i] ||
				  mix->eq_applied_gain_db[i] !=
					  eq_band_gain_db[i] ||
				  mix->eq_applied_q[i] != eq_band_q[i];
		}
		if (changed) {
			struct master_mix_eq_band_params
				bands[MASTER_MIX_EQ_BANDS];
			for (int i = 0; i < MASTER_MIX_EQ_BANDS; i++) {
				bands[i].enabled = eq_band_enabled[i];
				bands[i].frequency_hz =
					eq_band_frequency_hz[i];
				bands[i].gain_db = eq_band_gain_db[i];
				bands[i].q = eq_band_q[i];
			}
			master_mix_eq_init(&mix->eq, bands,
					   mix->sample_rate);
			mix->eq_applied = true;
			mix->eq_applied_sample_rate = mix->sample_rate;
			for (int i = 0; i < MASTER_MIX_EQ_BANDS; i++) {
				mix->eq_applied_enabled[i] =
					eq_band_enabled[i];
				mix->eq_applied_frequency_hz[i] =
					eq_band_frequency_hz[i];
				mix->eq_applied_gain_db[i] = eq_band_gain_db[i];
				mix->eq_applied_q[i] = eq_band_q[i];
			}
		}
		master_mix_eq_process(&mix->eq, mix->bus, channels, frames);
	} else if (mix->eq_applied) {
		master_mix_eq_reset(&mix->eq);
		mix->eq_applied = false;
	}

	/* Optional bus compressor, before the limiter. Parameters are
	 * re-read each block; a change re-initialises the stage (envelope
	 * from silence) so a settings file with bad values is clamped. */
	float compressor_reduction = 0.0f;
	if (compressor_enabled) {
		if (!mix->compressor_applied ||
		    mix->compressor_applied_threshold_db !=
			    compressor_threshold_db ||
		    mix->compressor_applied_ratio != compressor_ratio ||
		    mix->compressor_applied_attack_ms != compressor_attack_ms ||
		    mix->compressor_applied_release_ms != compressor_release_ms) {
			master_mix_compressor_init(&mix->compressor,
						   compressor_threshold_db,
						   compressor_ratio,
						   compressor_attack_ms,
						   compressor_release_ms,
						   mix->sample_rate);
			mix->compressor_applied = true;
			mix->compressor_applied_threshold_db =
				compressor_threshold_db;
			mix->compressor_applied_ratio = compressor_ratio;
			mix->compressor_applied_attack_ms = compressor_attack_ms;
			mix->compressor_applied_release_ms =
				compressor_release_ms;
		}
		compressor_reduction = master_mix_compressor_process(
			&mix->compressor, mix->bus, channels, frames);
	} else if (mix->compressor_applied) {
		master_mix_compressor_reset(&mix->compressor);
		mix->compressor_applied = false;
	}

	/* The limiter keeps the bus at its threshold instead of letting a hot
	 * mix hard-clip. Off, the bus is clamped as before; switched off, the
	 * envelope is reset so switching it back on starts from unity. */
	float reduction = 0.0f;
	if (limiter_enabled) {
		if (mix->limiter_applied_threshold_db != limiter_threshold_db ||
		    mix->limiter_applied_release_ms != limiter_release_ms) {
			master_mix_limiter_init(&mix->limiter,
				master_mix_loudness_db_to_linear(
					limiter_threshold_db),
				limiter_release_ms, mix->sample_rate);
			mix->limiter_applied_threshold_db = limiter_threshold_db;
			mix->limiter_applied_release_ms = limiter_release_ms;
		}
		reduction = master_mix_limiter_process(&mix->limiter, mix->bus,
						       channels, frames);
	} else {
		master_mix_limiter_reset(&mix->limiter);
	}

	/* Peak of the processed bus - after compressor and limiter, before
	 * the safety clamp. This is the actual output of the bus chain: while
	 * the limiter or the compressor hold a hot mix below 0 dBFS there is
	 * no clipping, so the indicator must stay dark. */
	const float chain_peak =
		master_mix_dsp_peak(mix->bus, channels, frames);

	/* Safety net for the unclamped path and for rounding in the limiter. */
	master_mix_dsp_clamp(mix->bus, channels, frames);
	post_peak = master_mix_dsp_peak(mix->bus, channels, frames);

	/* Bus recorder: copy the processed bus (post limiter and clamp, pre
	 * monitor volume) into the ring. This is only a memory copy and atomic
	 * bookkeeping on the audio thread - the writer thread converts and
	 * writes the WAV file, so no file I/O or allocation happens here. */
	if (recorder) {
		const float *planes[MAX_AUDIO_CHANNELS];
		for (int c = 0; c < channels; c++)
			planes[c] = mix->bus + (size_t)c * frames;
		master_mix_recorder_push(recorder, planes, frames);
	}

	/* Loudness / RMS / true-peak measurement of the mastered bus, before
	 * the monitor volume (the meter shows the bus, not the headphones). */
	struct master_mix_loudness_result loudness;
	master_mix_loudness_process(&mix->loudness, mix->bus, channels, frames,
				    &loudness);

	/* Publish the level snapshot. */
	pthread_mutex_lock(&mix->levels_mutex);
	struct master_mix_levels *lv = &mix->levels;
	lv->active = true;
	lv->pre_peak = pre_peak;
	lv->peak = post_peak;
	lv->clipping = chain_peak > 1.0f;
	lv->limiter_reduction = reduction;
	lv->compressor_reduction = compressor_reduction;
	lv->rms = loudness.rms;
	lv->true_peak = loudness.true_peak;
	lv->momentary_lufs = loudness.momentary_lufs;
	lv->short_lufs = loudness.short_lufs;
	lv->peak_hold = master_mix_dsp_peak_hold(post_peak, lv->peak_hold);
	lv->stream_peak = stream_loudness.peak;
	lv->stream_true_peak = stream_loudness.true_peak;
	lv->stream_momentary_lufs = stream_loudness.momentary_lufs;
	lv->stream_short_lufs = stream_loudness.short_lufs;
	lv->stream_clipping = stream_loudness.peak > 1.0f;
	lv->stream_mask = stream_mask;
	lv->stream_record_mask = stream_record_mask;
	lv->stream_from_obs = stream_from_obs;
	lv->stream_record_differs = stream_record_differs;
	for (int i = 0; i < MASTER_MIX_MAX_TRACKS; i++)
		lv->track_peaks[i] = track_peaks[i];
	pthread_mutex_unlock(&mix->levels_mutex);

	/* Per-track monitor outputs: each plays one post-track-fader track on
	 * its own device, at its own level. Independent of the master fader
	 * and of the other sends, so one device can carry e.g. only the mic. */
	for (size_t s = 0; s < MASTER_MIX_MAX_MONITOR_OUTPUTS; s++) {
		if (!send_output[s] || send_track[s] < 0 ||
		    send_track[s] >= MASTER_MIX_MAX_TRACKS ||
		    !mix->send_buffers[s])
			continue;
		const float *src = mix->mix_buffers[send_track[s]];
		if (!src)
			continue;
		const size_t samples = (size_t)channels * frames;
		memcpy(mix->send_buffers[s], src, samples * sizeof(float));
		master_mix_dsp_apply_gain(mix->send_buffers[s], channels, frames,
					  send_gain[s]);
		struct obs_audio_data ad;
		memset(&ad, 0, sizeof(ad));
		for (int c = 0; c < channels; c++)
			ad.data[c] = (uint8_t *)(mix->send_buffers[s] +
						 (size_t)c * frames);
		ad.frames = (uint32_t)frames;
		ad.timestamp = mix->cycles.last_timestamp;
		master_mix_output_audio(send_output[s], &ad);
	}

	/* Monitor volume: scales only what is played back. It runs after the
	 * level snapshot above (which is what the meter and the clipping
	 * indicator show), after the limiter (so turning the headphones down
	 * cannot undo its protection) and before both playback paths. The top
	 * of its range is 1.0, so it can never push the bus past full scale,
	 * and the next sum overwrites the bus anyway - scaling it in place
	 * costs no buffer and no copy in the audio thread. */
	if (master_mix_ramp_active(&mix->monitor_ramp) ||
	    mix->monitor_ramp.current != 1.0f)
		(void)master_mix_ramp_apply(&mix->monitor_ramp, mix->bus,
					    channels, frames);

	/* Play the mastered bus back on the selected device (if any). The
	 * resampling happens inside the output; the gain above is already
	 * applied. This runs on the OBS audio thread, like the reference
	 * implementation. */
	if (output) {
		struct obs_audio_data ad;
		memset(&ad, 0, sizeof(ad));
		for (int c = 0; c < channels; c++)
			ad.data[c] =
				(uint8_t *)(mix->bus + (size_t)c * frames);
		ad.frames = (uint32_t)frames;
		ad.timestamp = mix->cycles.last_timestamp;
		master_mix_output_audio(output, &ad);
	}

	/* The outputs are no longer touched in this block. Releasing the lock
	 * here lets the UI thread replace and destroy them while OBS handles
	 * the private source below. */
	pthread_mutex_unlock(&mix->outputs_mutex);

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
			mix->cycles.last_timestamp, frames, mix->sample_rate);
		obs_source_output_audio(mix->source, &oa);
	}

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

	float *dst = mix->mix_buffers[mix_idx];
	const float peak = master_mix_dsp_capture(
		dst, (const float *const *)data->data, channels, frames);
	mix->track_peaks_pending[mix_idx] = peak;

	/* The tracker decides which cycle a block belongs to, when a cycle is
	 * complete and which mixes count as silent (see master-mix-cycle.h). */
	uint32_t silent = 0;
	const bool complete = master_mix_cycle_add(
		&mix->cycles, (unsigned)mix_idx, data->timestamp, frames, &silent);

	/* A mix that missed two cycles in a row has no audio for this one:
	 * clear its capture buffer, otherwise the last block it ever delivered
	 * would stay in the sum (and in the track meter) forever. This runs
	 * right when the silence is declared, so a block that still shows up
	 * later in the same cycle simply captures over the cleared buffer. */
	for (size_t i = 0; i < MASTER_MIX_MAX_TRACKS; i++) {
		if (!(silent & (1u << i)))
			continue;
		memset(mix->mix_buffers[i], 0,
		       (size_t)mix->channels * mix->mix_frames * sizeof(float));
		mix->track_peaks_pending[i] = 0.0f;
	}

	if (complete)
		finalise_master(mix);
}

/* Trim All Sources
 *
 * The bookkeeping - which sources are scaled, their own fader values (the
 * "base volumes") and the journal that carries those volumes across sessions
 * - lives in master-mix-trim.c, which has no OBS dependency and is unit
 * tested. What stays here is the OBS glue: enumerating sources, hooking their
 * volume/destroy signals and applying the volumes. */

/* Resolves a tracked source to the name the journal stores. */
static const char *trim_source_name(const void *source, void *context)
{
	UNUSED_PARAMETER(context);
	return obs_source_get_name((const obs_source_t *)source);
}

/* Resolves a tracked source to the UUID that links it across sessions and
 * renames (journal format v2). */
static const char *trim_source_uuid(const void *source, void *context)
{
	UNUSED_PARAMETER(context);
	return obs_source_get_uuid((const obs_source_t *)source);
}

/* Replaces the journal with a snapshot of the live trim entries. */
static void trim_journal_capture(struct master_mix *mix)
{
	master_mix_journal_capture(&mix->journal, &mix->trim, trim_source_name,
				   trim_source_uuid, NULL, mix->gain);
}

/* Fired whenever a source's volume changes (synchronously, also from our own
 * obs_source_set_volume calls - which are guarded by trim_updating). Keeps the
 * base volume in sync so the user's individual faders stay the source of
 * truth. */
static void trim_on_volume(void *param, calldata_t *cd)
{
	struct master_mix *mix = param;
	if (mix->trim_updating)
		return;

	obs_source_t *source = calldata_ptr(cd, "source");
	const float volume = (float)calldata_float(cd, "volume");

	/* ctrl_mutex is a leaf lock (never held across an OBS call), so taking
	 * it inside OBS' own signal emission is safe. */
	pthread_mutex_lock(&mix->ctrl_mutex);
	const float gain = mix->gain;
	pthread_mutex_unlock(&mix->ctrl_mutex);

	if (!master_mix_trim_rebase(&mix->trim, source, volume, gain))
		return;

	/* The journal on disk still carries the previous base volume. It is
	 * refreshed by the next periodic sync (this runs inside OBS' own signal
	 * emission, where writing files would be risky). */
	mix->journal_dirty = true;
}

/* Fired right before a source is freed; drop the entry (the source's signal
 * handlers die with it). Never touch the source here. */
static void trim_on_destroy(void *param, calldata_t *cd)
{
	struct master_mix *mix = param;
	obs_source_t *source = calldata_ptr(cd, "source");
	master_mix_trim_remove(&mix->trim, source);
}

static bool trim_source_eligible(obs_source_t *source)
{
	if (!source || obs_source_removed(source))
		return false;
	if ((obs_source_get_output_flags(source) & OBS_SOURCE_AUDIO) == 0)
		return false;
	/* Only sources that actually reach an output track belong to the real
	 * mix (this also excludes our own bus source, which has mixers = 0). */
	return obs_source_get_audio_mixers(source) != 0;
}

static void trim_apply_volume(struct master_mix *mix,
			      const struct master_mix_trim_entry *entry)
{
	const float volume = master_mix_trim_target(entry, mix->gain);
	mix->trim_updating = true;
	obs_source_set_volume((obs_source_t *)entry->source, volume);
	mix->trim_updating = false;
}

/* Re-applies the current master gain to every source that is already tracked.
 *
 * trim_enum_cb scales a source exactly once, when it is discovered, so without
 * this a gain change would leave every previously captured source at the
 * volume the fader had back then - only sources found after the change would
 * follow the fader.
 *
 * Every obs_source_set_volume() emits the synchronous "volume" signal, which
 * trim_on_volume ignores while trim_updating is raised; the base volumes are
 * therefore not rebased from our own writes. UI thread only (the entry array
 * is not synchronised). */
static void trim_apply_all(struct master_mix *mix)
{
	const size_t count = master_mix_trim_count(&mix->trim);
	for (size_t i = 0; i < count; i++)
		trim_apply_volume(mix, master_mix_trim_at(&mix->trim, i));
}

static bool trim_enum_cb(void *param, obs_source_t *source)
{
	struct master_mix *mix = param;
	if (master_mix_trim_find(&mix->trim, source) >= 0)
		return true;

	if (!trim_source_eligible(source))
		return true;

	struct master_mix_trim_entry *entry = master_mix_trim_add(
		&mix->trim, source, obs_source_get_volume(source));
	if (!entry)
		return true;

	signal_handler_t *sh = obs_source_get_signal_handler(source);
	if (sh) {
		signal_handler_connect(sh, "volume", trim_on_volume, mix);
		signal_handler_connect(sh, "destroy", trim_on_destroy, mix);
	}

	/* Bring a newly discovered source in line with the current trim. (At
	 * enable time base_volume was captured before this, so the first
	 * application is the trim taking effect.) */
	if (!close_float(mix->gain, 1.0f, 0.0001f))
		trim_apply_volume(mix, entry);

	mix->journal_dirty = true;
	return true;
}

/* Adds new sources and drops entries whose source vanished or lost its track
 * routing. Called at most once per second from the UI thread. */
static void trim_sync_sources(struct master_mix *mix)
{
	size_t i = 0;
	while (i < master_mix_trim_count(&mix->trim)) {
		const struct master_mix_trim_entry *entry =
			master_mix_trim_at(&mix->trim, i);
		obs_source_t *source = (obs_source_t *)entry->source;

		if (trim_source_eligible(source)) {
			i++;
			continue;
		}

		/* Source gone or no longer routed: drop the entry. The handlers
		 * have to be disconnected explicitly, because the source may
		 * outlive its routing. */
		signal_handler_t *sh = obs_source_get_signal_handler(source);
		if (sh) {
			signal_handler_disconnect(sh, "volume", trim_on_volume,
						  mix);
			signal_handler_disconnect(sh, "destroy", trim_on_destroy,
						  mix);
		}
		/* Removal moves the previous last entry to i, so the index must
		 * not advance here. */
		master_mix_trim_remove(&mix->trim, source);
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

	/* Keep the persisted journal close to the live state: OBS can save the
	 * scene collection at any moment, and the repair on the next start
	 * reads exactly this file. Writes stay bounded to one per second, and
	 * only happen while trim mode is on. */
	if (mix->journal_dirty)
		master_mix_save_settings();
}

static void trim_clear(struct master_mix *mix)
{
	const size_t count = master_mix_trim_count(&mix->trim);
	for (size_t i = 0; i < count; i++) {
		const struct master_mix_trim_entry *entry =
			master_mix_trim_at(&mix->trim, i);
		signal_handler_t *sh = obs_source_get_signal_handler(
			(obs_source_t *)entry->source);
		if (sh) {
			signal_handler_disconnect(sh, "volume", trim_on_volume,
						  mix);
			signal_handler_disconnect(sh, "destroy", trim_on_destroy,
						  mix);
		}
	}
	master_mix_trim_clear(&mix->trim);
	mix->last_trim_sync = 0;
}

/* The write master_mix_trim_restore_bases() performs: the user's own volume.
 * It runs inside trim_updating, which keeps trim_on_volume from rebasing the
 * base volume on our own write. */
static void trim_set_base_volume(const void *source, float volume,
				 void *context)
{
	UNUSED_PARAMETER(context);
	obs_source_set_volume((obs_source_t *)source, volume);
}

/* Restores every trimmed source to its base volume, drops the entries and
 * leaves trim mode off. The persisted journal is deliberately left alone: the
 * scene file OBS already wrote still contains the trimmed volumes, so the next
 * start needs it to repair them. Must only be called from the UI thread. */
static void trim_restore_all(struct master_mix *mix)
{
	if (master_mix_trim_count(&mix->trim) > 0) {
		mix->trim_updating = true;
		master_mix_trim_restore_bases(&mix->trim, trim_set_base_volume,
					      NULL);
		mix->trim_updating = false;
	}

	mix->trim_mode = false;
	trim_clear(mix);
}

/* Serialises the journal into the profile settings. */
static void trim_journal_write(obs_data_t *data, const struct master_mix *mix)
{
	obs_data_t *trim = obs_data_create();
	/* Format marker for the reader (and for anybody inspecting the file):
	 * v2 entries carry the source UUID next to the name. */
	obs_data_set_int(trim, "version", MASTER_MIX_TRIM_JOURNAL_VERSION);
	obs_data_set_bool(trim, "active", mix->journal.active);
	/* The mode itself. With journal data present but the mode off, the
	 * previous session ended cleanly (its exit restores the faders itself)
	 * or the journal could not be applied yet, so only the volumes are
	 * repaired and the mode stays off. */
	obs_data_set_bool(trim, "enabled", mix->trim_mode);
	obs_data_set_double(trim, "gain", (double)mix->journal.gain);

	obs_data_array_t *sources = obs_data_array_create();
	for (size_t i = 0; i < mix->journal.count; i++) {
		const struct master_mix_trim_journal_entry *entry =
			&mix->journal.entries[i];
		obs_data_t *item = obs_data_create();
		/* Empty for an entry that could not be resolved to a UUID (a
		 * source without one, or a v1 entry loaded from an older file);
		 * repair then falls back to the name. */
		obs_data_set_string(item, "uuid",
				    entry->uuid ? entry->uuid : "");
		obs_data_set_string(item, "name", entry->name);
		obs_data_set_double(item, "volume", (double)entry->volume);
		/* Persisted so a source that is missing for several starts
		 * finally expires instead of lingering in the profile. */
		obs_data_set_int(item, "misses", (long long)entry->misses);
		obs_data_array_push_back(sources, item);
		obs_data_release(item);
	}
	obs_data_set_array(trim, "sources", sources);
	obs_data_array_release(sources);

	obs_data_set_obj(data, "trim", trim);
	obs_data_release(trim);
}

/* Reads a journal back from the settings into memory (the repair happens
 * separately, in trim_journal_repair). */
static void trim_journal_load(struct master_mix *mix, obs_data_t *trim)
{
	master_mix_journal_clear(&mix->journal);
	mix->journal.gain = (float)obs_data_get_double(trim, "gain");

	obs_data_array_t *sources = obs_data_get_array(trim, "sources");
	if (!sources)
		return;

	for (size_t i = 0; i < obs_data_array_count(sources); i++) {
		obs_data_t *item = obs_data_array_item(sources, i);
		/* A v1 file has no "uuid" field, so this is an empty string and
		 * the entry stays name-matched. add_with_uuid() rejects a UUID or
		 * name that is already journaled, so a hand edited or duplicated
		 * entry cannot be applied twice. */
		if (master_mix_journal_add_with_uuid(
			    &mix->journal, obs_data_get_string(item, "uuid"),
			    obs_data_get_string(item, "name"),
			    (float)obs_data_get_double(item, "volume"))) {
			const long long misses =
				obs_data_get_int(item, "misses");
			if (misses > 0) {
				mix->journal.entries[mix->journal.count - 1]
					.misses = (unsigned)misses >
							  MASTER_MIX_JOURNAL_MAX_MISSES
						  ? MASTER_MIX_JOURNAL_MAX_MISSES
						  : (unsigned)misses;
			}
		}
		obs_data_release(item);
	}
	obs_data_array_release(sources);
}

/* Counts a journal entry the repair could not use and retires it once it has
 * been unmatched for MASTER_MIX_JOURNAL_MAX_MISSES starts. Returns true when
 * the entry was dropped. */
static bool trim_journal_miss(struct master_mix *mix, size_t index)
{
	const struct master_mix_trim_journal_entry *entry =
		&mix->journal.entries[index];

	/* The counter is persisted with the journal, so the next start
	 * continues counting instead of starting over. */
	mix->journal_dirty = true;

	if (!master_mix_journal_note_miss(&mix->journal, index)) {
		blog(LOG_INFO,
		     "[Master Audio Mix] trim journal: no audio source for "
		     "'%s' (miss %u of %d), keeping its stored volume %.2f "
		     "for a later start",
		     entry->name, entry->misses, MASTER_MIX_JOURNAL_MAX_MISSES,
		     (double)entry->volume);
		return false;
	}

	blog(LOG_WARNING,
	     "[Master Audio Mix] trim journal: no audio source for '%s' in "
	     "%d start(s), dropping its stored volume %.2f - a renamed or "
	     "deleted source must not hand its volume to a source that takes "
	     "the name later",
	     entry->name, MASTER_MIX_JOURNAL_MAX_MISSES,
	     (double)entry->volume);
	master_mix_journal_remove(&mix->journal, index);
	return true;
}

/* Puts the pre-trim volumes back after a session that ended while trimming.
 * Returns how many sources were repaired.
 *
 * A v2 entry is matched by the source UUID, so renaming a source between two
 * sessions no longer loses its volume. Only an entry *without* a UUID (one
 * written by format v1) falls back to the name; a v2 entry whose UUID is gone
 * is counted as missing instead, because a different source that took the old
 * name must not inherit a stranger's volume. Missing entries are kept for a
 * later start (the source may just live in another scene collection) and
 * dropped after MASTER_MIX_JOURNAL_MAX_MISSES starts. Nothing here is
 * silent - every entry that cannot be applied is logged with its name, and a
 * summary is published for the dock. UI thread only. */
static int trim_journal_repair(struct master_mix *mix)
{
	int repaired = 0;
	int kept = 0;
	int expired = 0;
	const size_t total = mix->journal.count;

	size_t i = 0;
	while (i < mix->journal.count) {
		const struct master_mix_trim_journal_entry *entry =
			&mix->journal.entries[i];
		const bool has_uuid = entry->uuid && *entry->uuid;

		/* The UUID survives a rename and is persisted in the scene
		 * collection, so it is the primary link. */
		obs_source_t *source =
			has_uuid ? obs_get_source_by_uuid(entry->uuid) : NULL;
		/* Legacy entries have nothing else to go by. */
		if (!source && !has_uuid)
			source = obs_get_source_by_name(entry->name);

		if (source &&
		    (obs_source_get_output_flags(source) & OBS_SOURCE_AUDIO)) {
			obs_source_set_volume(source, entry->volume);
			repaired++;
			obs_source_release(source);
			/* Retire exactly this entry; removal moves the last
			 * entry into its slot, so the index stays where it is. */
			master_mix_journal_remove(&mix->journal, i);
			continue;
		}
		if (source)
			obs_source_release(source);

		/* Name not found, or what carries it can never take a volume.
		 * Keep the entry unless it has been missing for too long. */
		if (trim_journal_miss(mix, i))
			expired++;
		else
			kept++;
		i++;
	}

	blog(LOG_INFO,
	     "[Master Audio Mix] trim journal: repaired %d of %d source "
	     "volume(s) left trimmed by the previous session (fader was %.2f, "
	     "%d entry(ies) kept, %d dropped after %d miss(es))",
	     repaired, (int)total, (double)mix->journal.gain, kept, expired,
	     MASTER_MIX_JOURNAL_MAX_MISSES);

	/* Why the faders moved on startup, or why some of them did not come
	 * back, belongs in the dock - not only in the log. */
	if (expired > 0 || kept > 0) {
		const int values[4] = {repaired, (int)total, kept, expired};
		report_status(MASTER_MIX_STATUS_WARNING, STATUS_TOPIC_TRIM,
			      MASTER_MIX_STATUS_MESSAGE_TRIM_JOURNAL_PARTIAL,
			      NULL, values, 4);
	} else if (repaired > 0) {
		const int values[1] = {repaired};
		report_status(MASTER_MIX_STATUS_INFO, STATUS_TOPIC_TRIM,
			      MASTER_MIX_STATUS_MESSAGE_TRIM_JOURNAL_RESTORED,
			      NULL, values, 1);
	}

	return repaired;
}

/* Monitoring loop check
 *
 * The master bus is played on a device (OBS monitoring or the direct output
 * device), and a Desktop Audio source records that same device and sums the
 * bus back into the tracks. The plugin cannot close the loop, but it can name
 * it. The check used to run only in the dock's refresh loop, so a closed dock
 * meant neither a warning nor a log line; it now runs on the module's timer
 * (master_mix_device_tick) and can be forced by the dock after a change. The
 * dock only renders the result. UI thread only. */

static const char *loop_paths_text(unsigned paths)
{
	if (paths == (MASTER_MIX_LOOP_PATH_MONITORING |
		      MASTER_MIX_LOOP_PATH_OUTPUT))
		return "monitoring and the output device";
	if (paths & MASTER_MIX_LOOP_PATH_MONITORING)
		return "monitoring";
	if ((paths & MASTER_MIX_LOOP_PATH_OUTPUT) &&
	    (paths & MASTER_MIX_LOOP_PATH_SEND))
		return "the output device and a monitor output";
	if (paths & MASTER_MIX_LOOP_PATH_OUTPUT)
		return "the output device";
	if (paths & MASTER_MIX_LOOP_PATH_SEND)
		return "a monitor output";
	return "the output device";
}

static bool is_desktop_audio_source_id(const char *id)
{
	if (!id)
		return false;
	return strcmp(id, "wasapi_output_capture") == 0 ||
	       strcmp(id, "pulse_output_capture") == 0 ||
	       strcmp(id, "coreaudio_output_capture") == 0;
}

/* "Audio"/"MonitoringDeviceId" is the key Settings > Audio writes; a missing
 * key means the default device, exactly as in OBS itself. */
static void monitoring_device_id(char *out, size_t size)
{
	config_t *config = obs_frontend_get_profile_config();
	const char *id = config ? config_get_string(config, "Audio",
						   "MonitoringDeviceId")
				: NULL;
	if (!id || !*id)
		id = "default";
	snprintf(out, size, "%s", id);
}

struct loop_device_name {
	const char *id;
	char name[MASTER_MIX_LOOP_DEVICE_MAX];
	bool found;
};

static bool loop_device_name_cb(void *data, const char *name, const char *id)
{
	struct loop_device_name *lookup = data;

	if (!lookup->id || !id || strcmp(lookup->id, id) != 0)
		return true;
	if (!name || !*name)
		return true;
	snprintf(lookup->name, sizeof(lookup->name), "%s", name);
	lookup->found = true;
	return false;
}

/* Defined below the source scan: the scan resolves the default endpoint lazily
 * through it when a source device says "default". */
static const char *loop_default_output_id(struct master_mix *mix, uint64_t now);

struct monitor_loop_scan {
	struct master_mix *mix;
	uint64_t now;
	const char *monitor_id;
	const char *output_id;
	const char *default_id;
	const char *extra_ids[MASTER_MIX_MAX_MONITOR_OUTPUTS];
	size_t extra_count;
	struct master_mix_monitor_loop loop;
};

static bool find_monitor_loop_source(void *data, obs_source_t *source)
{
	struct monitor_loop_scan *scan = data;

	if (scan->loop.active)
		return false; /* one source is enough to name the loop */
	if (!is_desktop_audio_source_id(obs_source_get_id(source)))
		return true;
	if (!(obs_source_get_output_flags(source) & OBS_SOURCE_AUDIO))
		return true;
	/* An inactive source produces no audio, and a source that reaches no
	 * output track is not part of the sum the bus is made of. */
	if (!obs_source_active(source))
		return true;
	if (!(obs_source_get_audio_mixers(source) & 0x3Fu))
		return true;

	obs_data_t *settings = obs_source_get_settings(source);
	const char *device = obs_data_get_string(settings, "device_id");

	/* Resolve the default endpoint only when a side actually says
	 * "default": querying WASAPI or PulseAudio can block for up to a
	 * second on a busy server, and a concrete pair needs no answer. */
	const char *default_id = scan->default_id;
	if (!default_id && master_mix_device_is_default(device)) {
		default_id = loop_default_output_id(scan->mix, scan->now);
		scan->default_id = default_id;
	}
	unsigned paths = master_mix_device_loop_paths(
		device, scan->monitor_id, scan->output_id, default_id);
	/* A per-track monitor output on the same device is the same loop. */
	for (size_t i = 0; i < scan->extra_count && !paths; i++) {
		if (scan->extra_ids[i] && *scan->extra_ids[i] &&
		    (master_mix_device_loop_paths(device, "", scan->extra_ids[i],
					  default_id) &
			     MASTER_MIX_LOOP_PATH_OUTPUT))
			paths |= MASTER_MIX_LOOP_PATH_SEND;
	}
	if (paths) {
		const char *name = obs_source_get_name(source);
		scan->loop.active = true;
		scan->loop.paths = paths;
		snprintf(scan->loop.source, sizeof(scan->loop.source), "%s",
			 name && *name ? name : "Desktop Audio");

		/* Show the device the user can recognise: resolve a "default"
		 * source to the current default endpoint and look up its
		 * friendly name, falling back to the id when it is not in the
		 * enumerable list. */
		const char *display_id = device ? device : "";
		if (master_mix_device_is_default(device) && default_id &&
		    *default_id)
			display_id = default_id;

		struct loop_device_name lookup = {display_id, {0}, false};
		obs_enum_audio_monitoring_devices(loop_device_name_cb,
						  &lookup);
		snprintf(scan->loop.device, sizeof(scan->loop.device), "%s",
			 lookup.found ? lookup.name : display_id);
	}
	obs_data_release(settings);
	return !scan->loop.active;
}

/* The backend resolves "default" without opening a device. Asking WASAPI or
 * PulseAudio is not free, so the answer is kept for five seconds while the
 * check itself runs once a second. */
static const char *loop_default_output_id(struct master_mix *mix, uint64_t now)
{
	if (mix->loop_default_attempted &&
	    now >= mix->loop_default_checked_ns &&
	    now - mix->loop_default_checked_ns <= 5000000000ULL)
		return mix->loop_default_id;

	bfree(mix->loop_default_id);
	mix->loop_default_id = master_mix_default_output_device_id();
	mix->loop_default_checked_ns = now;
	mix->loop_default_attempted = true;
	return mix->loop_default_id;
}

/* Runs the check at most once a second unless @p force is set (the dock asks
 * right after a change). One log line per appearance: a loop that stays does
 * not repeat it, and once it is gone the next one is news again. */
static void monitor_loop_check(struct master_mix *mix, bool force)
{
	const uint64_t now = os_gettime_ns();
	if (!force && !master_mix_device_retry_due(now, mix->loop_checked_ns,
						 1000000000ULL))
		return;
	mix->loop_checked_ns = now;

	struct monitor_loop_scan scan;
	memset(&scan, 0, sizeof(scan));

	char monitor_id[MASTER_MIX_LOOP_DEVICE_MAX] = "";
	if (mix->monitoring)
		monitoring_device_id(monitor_id, sizeof(monitor_id));
	const char *output_id = mix->output_device_id && *mix->output_device_id
					? mix->output_device_id
					: "";
	scan.monitor_id = monitor_id;
	scan.output_id = output_id;
	for (size_t i = 0; i < mix->monitor_output_count &&
			    i < MASTER_MIX_MAX_MONITOR_OUTPUTS;
	     i++) {
		if (mix->monitor_outputs[i].device[0])
			scan.extra_ids[scan.extra_count++] =
				mix->monitor_outputs[i].device;
	}

	if (*monitor_id || *output_id || scan.extra_count) {
		bool wants_default = master_mix_device_is_default(
					     monitor_id) ||
					master_mix_device_is_default(output_id);
		for (size_t i = 0; i < scan.extra_count && !wants_default;
		     i++)
			wants_default = master_mix_device_is_default(
				scan.extra_ids[i]);
		if (wants_default)
			scan.default_id = loop_default_output_id(mix, now);
		scan.mix = mix;
		scan.now = now;
		obs_enum_sources(find_monitor_loop_source, &scan);
	}

	mix->loop = scan.loop;
	if (master_mix_device_loop_should_log(mix->loop.active,
					      &mix->loop_logged)) {
		blog(LOG_WARNING,
		     "[Master Audio Mix] Desktop Audio source '%s' records the "
		     "device '%s' the master bus plays on via %s: the bus is "
		     "summed into itself (monitoring loop)",
		     mix->loop.source, mix->loop.device,
		     loop_paths_text(mix->loop.paths));
	}
}

void master_mix_refresh_monitor_loop(void)
{
	struct master_mix *mix = &g_mix;
	if (!mix->active)
		return;
	monitor_loop_check(mix, true);
}

bool master_mix_get_monitor_loop(struct master_mix_monitor_loop *out)
{
	if (!out)
		return false;
	*out = g_mix.loop;
	return out->active;
}

/* Public API */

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
	mix->monitor_gain = 1.0f;
	mix->limiter_threshold_db = -1.0f;
	mix->limiter_release_ms = 100.0f;
	mix->limiter_applied_threshold_db = -1.0f;
	mix->limiter_applied_release_ms = 100.0f;
	mix->compressor_threshold_db = MASTER_MIX_COMPRESS_DEFAULT_THRESHOLD_DB;
	mix->compressor_ratio = MASTER_MIX_COMPRESS_DEFAULT_RATIO;
	mix->compressor_attack_ms = MASTER_MIX_COMPRESS_DEFAULT_ATTACK_MS;
	mix->compressor_release_ms = MASTER_MIX_COMPRESS_DEFAULT_RELEASE_MS;
	mix->duck_trigger_track = 0;
	mix->duck_target_track = 1;
	mix->duck_amount_db = MASTER_MIX_DUCK_DEFAULT_AMOUNT_DB;
	mix->eq_enabled = false;
	for (int i = 0; i < MASTER_MIX_EQ_BANDS; i++) {
		const struct master_mix_eq_band_params def =
			master_mix_eq_band_default(i);
		mix->eq_band_enabled[i] = def.enabled;
		mix->eq_band_frequency_hz[i] = def.frequency_hz;
		mix->eq_band_gain_db[i] = def.gain_db;
		mix->eq_band_q[i] = def.q;
	}
	memset(&mix->eq, 0, sizeof(mix->eq));
	mix->eq_applied = false;
	for (int i = 0; i < MASTER_MIX_MAX_TRACKS; i++) {
		mix->track_gain[i] = MASTER_MIX_TRACK_GAIN_DEFAULT;
		mix->track_muted[i] = false;
	}
	master_mix_ramp_init(&mix->master_ramp, mix->sample_rate, 1.0f);
	master_mix_ramp_init(&mix->monitor_ramp, mix->sample_rate, 1.0f);
	for (int i = 0; i < MASTER_MIX_MAX_TRACKS; i++)
		master_mix_ramp_init(&mix->track_ramps[i], mix->sample_rate,
				     MASTER_MIX_TRACK_GAIN_DEFAULT);
	mix->ramp_snap = true;
	mix->stream_auto = true;
	mix->stream_manual_mask = MASTER_MIX_STREAM_MASK_ALL;
	mix->stream_mask = MASTER_MIX_STREAM_MASK_ALL;
	mix->stream_record_mask = MASTER_MIX_STREAM_MASK_ALL;
	mix->stream_from_obs = false;
	mix->stream_record_differs = false;
	mix->meter_mode = 0;
	mix->record_format = MASTER_MIX_RECORD_FORMAT_FLOAT32;
	master_mix_presets_init(&mix->presets);
	master_mix_limiter_init(&mix->limiter, MASTER_MIX_LIMITER_THRESHOLD,
				MASTER_MIX_LIMITER_RELEASE_MS, mix->sample_rate);
	master_mix_cycle_reset(&mix->cycles, MASTER_MIX_MAX_TRACKS);

	if (mix->channels <= 0 || mix->channels > MAX_AUDIO_CHANNELS) {
		blog(LOG_ERROR, "[Master Audio Mix] unsupported speaker layout");
		return false;
	}
	master_mix_loudness_init(&mix->loudness, mix->sample_rate, mix->channels);
	master_mix_loudness_init(&mix->stream_loudness, mix->sample_rate,
				 mix->channels);

	pthread_mutex_init_value(&mix->ctrl_mutex);
	pthread_mutex_init_value(&mix->outputs_mutex);
	pthread_mutex_init_value(&mix->levels_mutex);
	if (pthread_mutex_init(&mix->ctrl_mutex, NULL) != 0 ||
	    pthread_mutex_init(&mix->outputs_mutex, NULL) != 0 ||
	    pthread_mutex_init(&mix->levels_mutex, NULL) != 0) {
		blog(LOG_ERROR, "[Master Audio Mix] failed to init mutexes");
		return false;
	}

	const size_t frames = mix->mix_frames;
	for (int i = 0; i < MASTER_MIX_MAX_TRACKS; i++)
		mix->mix_buffers[i] =
			bzalloc((size_t)mix->channels * frames * sizeof(float));
	mix->bus = bzalloc((size_t)mix->channels * frames * sizeof(float));
	mix->stream_bus = bzalloc((size_t)mix->channels * frames * sizeof(float));
	for (size_t i = 0; i < MASTER_MIX_MAX_MONITOR_OUTPUTS; i++)
		mix->send_buffers[i] =
			bzalloc((size_t)mix->channels * frames * sizeof(float));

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
	 * rate. allow_clipping keeps values above 0 dBFS so the bus stages and
	 * the clipping indicator see the real peaks instead of a clamped
	 * signal. */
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

	/* Put the individual faders back while the entries still exist.
	 * Leaving them scaled turns the trimmed volumes into the user's
	 * fader values for anything that reads them afterwards. The scene
	 * collection OBS already wrote is repaired from the trim journal on
	 * the next start (the journal itself is freed below, not written). */
	trim_restore_all(mix);
	master_mix_trim_free(&mix->trim);
	master_mix_journal_free(&mix->journal);

	/* Detach from the audio output before freeing anything, so no
	 * callback can touch the buffers we are about to release. */
	for (size_t i = 0; i < MASTER_MIX_MAX_TRACKS; i++)
		obs_remove_raw_audio_callback(i, on_mix_audio, mix);

	/* Detached above, so no audio callback can be inside an output any
	 * more: the current outputs and the recorder can be torn down here on
	 * the UI thread (the recorder drains its ring and finalizes the WAV). */
	recorder_shutdown(mix);
	if (mix->output) {
		master_mix_output_destroy(mix->output);
		mix->output = NULL;
	}
	for (size_t i = 0; i < MASTER_MIX_MAX_MONITOR_OUTPUTS; i++) {
		if (mix->send_slots[i].output) {
			master_mix_output_destroy(mix->send_slots[i].output);
			mix->send_slots[i].output = NULL;
		}
		bfree(mix->send_buffers[i]);
		mix->send_buffers[i] = NULL;
	}
	mix->monitor_output_count = 0;
	bfree(mix->output_device_id);
	mix->output_device_id = NULL;
	mix->output_device_pending = false;
	mix->output_device_open_retry = false;
	mix->output_device_open_attempts = 0;
	mix->output_device_failure_reported = false;
	mix->output_device_checked = 0;
	memset(&mix->loop, 0, sizeof(mix->loop));
	mix->loop_checked_ns = 0;
	mix->loop_logged = false;
	bfree(mix->loop_default_id);
	mix->loop_default_id = NULL;
	mix->loop_default_checked_ns = 0;
	mix->loop_default_attempted = false;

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
	bfree(mix->stream_bus);
	mix->stream_bus = NULL;
	bfree(mix->record_dir);
	mix->record_dir = NULL;
	mix->record_format = MASTER_MIX_RECORD_FORMAT_FLOAT32;

	pthread_mutex_destroy(&mix->ctrl_mutex);
	pthread_mutex_destroy(&mix->outputs_mutex);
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

	/* In trim mode the fader drives every source: rescale the sources that
	 * are already tracked, then pick up any that appeared since the last
	 * sync (trim_sync_sources applies the gain to those while adding). */
	if (mix->trim_mode) {
		trim_apply_all(mix);
		trim_sync_sources(mix);
	}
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

void master_mix_set_monitor_gain(float gain)
{
	struct master_mix *mix = &g_mix;
	if (!mix->active)
		return;
	/* 0 is a silent monitor path, 1.0 is the mastered bus. A boost is
	 * deliberately not offered: it would sit behind the limiter and
	 * simply clip again. */
	if (gain < 0.0f)
		gain = 0.0f;
	if (gain > 1.0f)
		gain = 1.0f;
	pthread_mutex_lock(&mix->ctrl_mutex);
	mix->monitor_gain = gain;
	pthread_mutex_unlock(&mix->ctrl_mutex);
}

float master_mix_get_monitor_gain(void)
{
	struct master_mix *mix = &g_mix;
	float gain = 1.0f;
	pthread_mutex_lock(&mix->ctrl_mutex);
	gain = mix->monitor_gain;
	pthread_mutex_unlock(&mix->ctrl_mutex);
	return gain;
}

void master_mix_set_limiter(bool enabled)
{
	struct master_mix *mix = &g_mix;
	if (!mix->active)
		return;
	pthread_mutex_lock(&mix->ctrl_mutex);
	mix->limiter_enabled = enabled;
	pthread_mutex_unlock(&mix->ctrl_mutex);
}

bool master_mix_get_limiter(void)
{
	struct master_mix *mix = &g_mix;
	bool enabled = false;
	pthread_mutex_lock(&mix->ctrl_mutex);
	enabled = mix->limiter_enabled;
	pthread_mutex_unlock(&mix->ctrl_mutex);
	return enabled;
}

static float clamp_value(float value, float lo, float hi, float fallback)
{
	if (!(value == value))
		return fallback;
	if (value < lo)
		return lo;
	if (value > hi)
		return hi;
	return value;
}

void master_mix_set_limiter_params(float threshold_db, float release_ms)
{
	struct master_mix *mix = &g_mix;
	if (!mix->active)
		return;
	threshold_db = clamp_value(threshold_db, -20.0f, 0.0f, -1.0f);
	release_ms = clamp_value(release_ms, 10.0f, 1000.0f, 100.0f);
	pthread_mutex_lock(&mix->ctrl_mutex);
	mix->limiter_threshold_db = threshold_db;
	mix->limiter_release_ms = release_ms;
	mix->revision++;
	pthread_mutex_unlock(&mix->ctrl_mutex);
}

void master_mix_get_limiter_params(float *threshold_db, float *release_ms)
{
	struct master_mix *mix = &g_mix;
	pthread_mutex_lock(&mix->ctrl_mutex);
	if (threshold_db)
		*threshold_db = mix->limiter_threshold_db;
	if (release_ms)
		*release_ms = mix->limiter_release_ms;
	pthread_mutex_unlock(&mix->ctrl_mutex);
}

void master_mix_set_track_gain(int track, float gain)
{
	struct master_mix *mix = &g_mix;
	if (!mix->active || track < 0 || track >= MASTER_MIX_MAX_TRACKS)
		return;
	pthread_mutex_lock(&mix->ctrl_mutex);
	mix->track_gain[track] = master_mix_track_gain_clamp(gain);
	mix->revision++;
	pthread_mutex_unlock(&mix->ctrl_mutex);
}

float master_mix_get_track_gain(int track)
{
	struct master_mix *mix = &g_mix;
	if (track < 0 || track >= MASTER_MIX_MAX_TRACKS)
		return 1.0f;
	float gain;
	pthread_mutex_lock(&mix->ctrl_mutex);
	gain = mix->track_gain[track];
	pthread_mutex_unlock(&mix->ctrl_mutex);
	return gain;
}

void master_mix_set_track_muted(int track, bool muted)
{
	struct master_mix *mix = &g_mix;
	if (!mix->active || track < 0 || track >= MASTER_MIX_MAX_TRACKS)
		return;
	pthread_mutex_lock(&mix->ctrl_mutex);
	mix->track_muted[track] = muted;
	mix->revision++;
	pthread_mutex_unlock(&mix->ctrl_mutex);
}

bool master_mix_get_track_muted(int track)
{
	struct master_mix *mix = &g_mix;
	if (track < 0 || track >= MASTER_MIX_MAX_TRACKS)
		return false;
	bool muted;
	pthread_mutex_lock(&mix->ctrl_mutex);
	muted = mix->track_muted[track];
	pthread_mutex_unlock(&mix->ctrl_mutex);
	return muted;
}

void master_mix_set_stream_auto(bool auto_read)
{
	struct master_mix *mix = &g_mix;
	if (!mix->active)
		return;
	bool changed = false;
	pthread_mutex_lock(&mix->ctrl_mutex);
	if (mix->stream_auto != auto_read) {
		mix->stream_auto = auto_read;
		changed = true;
	}
	stream_apply_routing_locked(mix);
	if (changed)
		mix->revision++;
	pthread_mutex_unlock(&mix->ctrl_mutex);
	mix->stream_routing_checked = 0;
	if (auto_read)
		stream_refresh_from_obs(mix, true);
}

bool master_mix_get_stream_auto(void)
{
	struct master_mix *mix = &g_mix;
	pthread_mutex_lock(&mix->ctrl_mutex);
	const bool auto_read = mix->stream_auto;
	pthread_mutex_unlock(&mix->ctrl_mutex);
	return auto_read;
}

void master_mix_set_stream_tracks(unsigned mask)
{
	struct master_mix *mix = &g_mix;
	if (!mix->active)
		return;
	pthread_mutex_lock(&mix->ctrl_mutex);
	mix->stream_manual_mask = master_mix_stream_mask(mask);
	mix->stream_auto = false;
	stream_apply_routing_locked(mix);
	mix->revision++;
	pthread_mutex_unlock(&mix->ctrl_mutex);
	mix->stream_routing_checked = 0;
}

unsigned master_mix_get_stream_tracks(void)
{
	struct master_mix *mix = &g_mix;
	pthread_mutex_lock(&mix->ctrl_mutex);
	const unsigned mask = mix->stream_mask;
	pthread_mutex_unlock(&mix->ctrl_mutex);
	return mask;
}

unsigned master_mix_get_record_tracks(void)
{
	struct master_mix *mix = &g_mix;
	pthread_mutex_lock(&mix->ctrl_mutex);
	const unsigned mask = mix->stream_record_mask;
	pthread_mutex_unlock(&mix->ctrl_mutex);
	return mask;
}

bool master_mix_stream_from_obs(void)
{
	struct master_mix *mix = &g_mix;
	pthread_mutex_lock(&mix->ctrl_mutex);
	const bool from_obs = mix->stream_from_obs;
	pthread_mutex_unlock(&mix->ctrl_mutex);
	return from_obs;
}

bool master_mix_stream_record_differs(void)
{
	struct master_mix *mix = &g_mix;
	pthread_mutex_lock(&mix->ctrl_mutex);
	const bool differs = mix->stream_record_differs;
	pthread_mutex_unlock(&mix->ctrl_mutex);
	return differs;
}

void master_mix_set_compressor(bool enabled)
{
	struct master_mix *mix = &g_mix;
	if (!mix->active)
		return;
	pthread_mutex_lock(&mix->ctrl_mutex);
	mix->compressor_enabled = enabled;
	mix->revision++;
	pthread_mutex_unlock(&mix->ctrl_mutex);
}

bool master_mix_get_compressor(void)
{
	struct master_mix *mix = &g_mix;
	pthread_mutex_lock(&mix->ctrl_mutex);
	const bool enabled = mix->compressor_enabled;
	pthread_mutex_unlock(&mix->ctrl_mutex);
	return enabled;
}

void master_mix_set_compressor_params(float threshold_db, float ratio,
				      float attack_ms, float release_ms)
{
	struct master_mix *mix = &g_mix;
	if (!mix->active)
		return;
	pthread_mutex_lock(&mix->ctrl_mutex);
	mix->compressor_threshold_db = clamp_value(
		threshold_db, -60.0f, 0.0f,
		MASTER_MIX_COMPRESS_DEFAULT_THRESHOLD_DB);
	mix->compressor_ratio = clamp_value(
		ratio, 1.0f, 20.0f, MASTER_MIX_COMPRESS_DEFAULT_RATIO);
	mix->compressor_attack_ms = clamp_value(
		attack_ms, 0.1f, 200.0f,
		MASTER_MIX_COMPRESS_DEFAULT_ATTACK_MS);
	mix->compressor_release_ms = clamp_value(
		release_ms, 1.0f, 2000.0f,
		MASTER_MIX_COMPRESS_DEFAULT_RELEASE_MS);
	mix->revision++;
	pthread_mutex_unlock(&mix->ctrl_mutex);
}

void master_mix_get_compressor_params(float *threshold_db, float *ratio,
				      float *attack_ms, float *release_ms)
{
	struct master_mix *mix = &g_mix;
	pthread_mutex_lock(&mix->ctrl_mutex);
	if (threshold_db)
		*threshold_db = mix->compressor_threshold_db;
	if (ratio)
		*ratio = mix->compressor_ratio;
	if (attack_ms)
		*attack_ms = mix->compressor_attack_ms;
	if (release_ms)
		*release_ms = mix->compressor_release_ms;
	pthread_mutex_unlock(&mix->ctrl_mutex);
}

void master_mix_set_ducking(bool enabled)
{
	struct master_mix *mix = &g_mix;
	if (!mix->active)
		return;
	pthread_mutex_lock(&mix->ctrl_mutex);
	mix->ducking_enabled = enabled;
	mix->revision++;
	pthread_mutex_unlock(&mix->ctrl_mutex);
}

bool master_mix_get_ducking(void)
{
	struct master_mix *mix = &g_mix;
	pthread_mutex_lock(&mix->ctrl_mutex);
	const bool enabled = mix->ducking_enabled;
	pthread_mutex_unlock(&mix->ctrl_mutex);
	return enabled;
}

void master_mix_set_ducking_params(int trigger_track, int target_track,
				   float amount_db)
{
	struct master_mix *mix = &g_mix;
	if (!mix->active)
		return;
	if (trigger_track < 0)
		trigger_track = 0;
	if (trigger_track >= MASTER_MIX_MAX_TRACKS)
		trigger_track = MASTER_MIX_MAX_TRACKS - 1;
	if (target_track < 0)
		target_track = 0;
	if (target_track >= MASTER_MIX_MAX_TRACKS)
		target_track = MASTER_MIX_MAX_TRACKS - 1;
	pthread_mutex_lock(&mix->ctrl_mutex);
	mix->duck_trigger_track = trigger_track;
	mix->duck_target_track = target_track;
	mix->duck_amount_db = clamp_value(amount_db, 0.0f, 30.0f,
					  MASTER_MIX_DUCK_DEFAULT_AMOUNT_DB);
	mix->revision++;
	pthread_mutex_unlock(&mix->ctrl_mutex);
}

void master_mix_get_ducking_params(int *trigger_track, int *target_track,
				   float *amount_db)
{
	struct master_mix *mix = &g_mix;
	pthread_mutex_lock(&mix->ctrl_mutex);
	if (trigger_track)
		*trigger_track = mix->duck_trigger_track;
	if (target_track)
		*target_track = mix->duck_target_track;
	if (amount_db)
		*amount_db = mix->duck_amount_db;
	pthread_mutex_unlock(&mix->ctrl_mutex);
}

void master_mix_set_eq(bool enabled)
{
	struct master_mix *mix = &g_mix;
	if (!mix->active)
		return;
	pthread_mutex_lock(&mix->ctrl_mutex);
	mix->eq_enabled = enabled;
	mix->revision++;
	pthread_mutex_unlock(&mix->ctrl_mutex);
}

bool master_mix_get_eq(void)
{
	struct master_mix *mix = &g_mix;
	pthread_mutex_lock(&mix->ctrl_mutex);
	const bool enabled = mix->eq_enabled;
	pthread_mutex_unlock(&mix->ctrl_mutex);
	return enabled;
}

void master_mix_set_eq_band(int band, bool enabled, float frequency_hz,
			    float gain_db, float q)
{
	struct master_mix *mix = &g_mix;
	if (!mix->active || band < 0 || band >= MASTER_MIX_EQ_BANDS)
		return;
	struct master_mix_eq_band_params params;
	params.enabled = enabled;
	params.frequency_hz = frequency_hz;
	params.gain_db = gain_db;
	params.q = q;
	master_mix_eq_band_sanitize(band, &params);
	pthread_mutex_lock(&mix->ctrl_mutex);
	mix->eq_band_enabled[band] = params.enabled;
	mix->eq_band_frequency_hz[band] = params.frequency_hz;
	mix->eq_band_gain_db[band] = params.gain_db;
	mix->eq_band_q[band] = params.q;
	mix->revision++;
	pthread_mutex_unlock(&mix->ctrl_mutex);
}

void master_mix_get_eq_band(int band, bool *enabled, float *frequency_hz,
			    float *gain_db, float *q)
{
	struct master_mix *mix = &g_mix;
	if (band < 0 || band >= MASTER_MIX_EQ_BANDS)
		return;
	pthread_mutex_lock(&mix->ctrl_mutex);
	if (enabled)
		*enabled = mix->eq_band_enabled[band];
	if (frequency_hz)
		*frequency_hz = mix->eq_band_frequency_hz[band];
	if (gain_db)
		*gain_db = mix->eq_band_gain_db[band];
	if (q)
		*q = mix->eq_band_q[band];
	pthread_mutex_unlock(&mix->ctrl_mutex);
}

void master_mix_set_meter_mode(int mode)
{
	struct master_mix *mix = &g_mix;
	if (!mix->active)
		return;
	if (mode < 0)
		mode = 0;
	if (mode > 2)
		mode = 2;
	pthread_mutex_lock(&mix->ctrl_mutex);
	mix->meter_mode = mode;
	mix->revision++;
	pthread_mutex_unlock(&mix->ctrl_mutex);
}

int master_mix_get_meter_mode(void)
{
	struct master_mix *mix = &g_mix;
	pthread_mutex_lock(&mix->ctrl_mutex);
	const int mode = mix->meter_mode;
	pthread_mutex_unlock(&mix->ctrl_mutex);
	return mode;
}

unsigned master_mix_get_revision(void)
{
	struct master_mix *mix = &g_mix;
	pthread_mutex_lock(&mix->ctrl_mutex);
	const unsigned revision = mix->revision;
	pthread_mutex_unlock(&mix->ctrl_mutex);
	return revision;
}

/* Fills @p state with the current controls. Caller holds ctrl_mutex. */
static void state_from_mix_locked(const struct master_mix *mix,
				  struct master_mix_state *state)
{
	memset(state, 0, sizeof(*state));
	state->gain = mix->gain;
	state->monitor_gain = mix->monitor_gain;
	state->muted = mix->muted;
	state->limiter = mix->limiter_enabled;
	state->limiter_threshold_db = mix->limiter_threshold_db;
	state->limiter_release_ms = mix->limiter_release_ms;
	state->compressor = mix->compressor_enabled;
	state->compressor_threshold_db = mix->compressor_threshold_db;
	state->compressor_ratio = mix->compressor_ratio;
	state->compressor_attack_ms = mix->compressor_attack_ms;
	state->compressor_release_ms = mix->compressor_release_ms;
	state->ducking = mix->ducking_enabled;
	state->duck_trigger_track = mix->duck_trigger_track;
	state->duck_target_track = mix->duck_target_track;
	state->duck_amount_db = mix->duck_amount_db;
	state->eq_enabled = mix->eq_enabled;
	for (int i = 0; i < MASTER_MIX_EQ_BANDS; i++) {
		state->eq_band_enabled[i] = mix->eq_band_enabled[i];
		state->eq_band_frequency_hz[i] = mix->eq_band_frequency_hz[i];
		state->eq_band_gain_db[i] = mix->eq_band_gain_db[i];
		state->eq_band_q[i] = mix->eq_band_q[i];
	}
	for (int i = 0; i < MASTER_MIX_PRESET_TRACKS; i++) {
		state->track_gain[i] = mix->track_gain[i];
		state->track_muted[i] = mix->track_muted[i];
	}
	master_mix_state_sanitize(state);
}

/* Applies @p state to the controls. Caller holds ctrl_mutex. */
static void state_to_mix_locked(struct master_mix *mix,
				const struct master_mix_state *state, bool snap)
{
	struct master_mix_state clean = *state;
	master_mix_state_sanitize(&clean);
	mix->gain = clean.gain;
	mix->monitor_gain = clean.monitor_gain;
	mix->muted = clean.muted;
	mix->limiter_enabled = clean.limiter;
	mix->limiter_threshold_db = clean.limiter_threshold_db;
	mix->limiter_release_ms = clean.limiter_release_ms;
	mix->compressor_enabled = clean.compressor;
	mix->compressor_threshold_db = clean.compressor_threshold_db;
	mix->compressor_ratio = clean.compressor_ratio;
	mix->compressor_attack_ms = clean.compressor_attack_ms;
	mix->compressor_release_ms = clean.compressor_release_ms;
	mix->ducking_enabled = clean.ducking;
	mix->duck_trigger_track = clean.duck_trigger_track;
	mix->duck_target_track = clean.duck_target_track;
	mix->duck_amount_db = clean.duck_amount_db;
	mix->eq_enabled = clean.eq_enabled;
	for (int i = 0; i < MASTER_MIX_EQ_BANDS; i++) {
		mix->eq_band_enabled[i] = clean.eq_band_enabled[i];
		mix->eq_band_frequency_hz[i] = clean.eq_band_frequency_hz[i];
		mix->eq_band_gain_db[i] = clean.eq_band_gain_db[i];
		mix->eq_band_q[i] = clean.eq_band_q[i];
	}
	for (int i = 0; i < MASTER_MIX_PRESET_TRACKS &&
			i < MASTER_MIX_MAX_TRACKS;
	     i++) {
		mix->track_gain[i] = clean.track_gain[i];
		mix->track_muted[i] = clean.track_muted[i];
	}
	if (snap)
		mix->ramp_snap = true;
	mix->revision++;
}

size_t master_mix_get_preset_count(void)
{
	struct master_mix *mix = &g_mix;
	pthread_mutex_lock(&mix->ctrl_mutex);
	const size_t count = mix->presets.count;
	pthread_mutex_unlock(&mix->ctrl_mutex);
	return count;
}

const char *master_mix_get_preset_name(size_t index)
{
	struct master_mix *mix = &g_mix;
	pthread_mutex_lock(&mix->ctrl_mutex);
	const char *name = index < mix->presets.count
				   ? mix->presets.items[index].name
				   : "";
	pthread_mutex_unlock(&mix->ctrl_mutex);
	return name;
}

int master_mix_get_preset_index(void)
{
	struct master_mix *mix = &g_mix;
	pthread_mutex_lock(&mix->ctrl_mutex);
	int index = mix->preset_cursor;
	if (index < 0)
		index = 0;
	if (mix->presets.count > 0 && index >= (int)mix->presets.count)
		index = (int)mix->presets.count - 1;
	pthread_mutex_unlock(&mix->ctrl_mutex);
	return index;
}

bool master_mix_save_preset(const char *name)
{
	struct master_mix *mix = &g_mix;
	if (!mix->active || !name)
		return false;
	pthread_mutex_lock(&mix->ctrl_mutex);
	struct master_mix_state state;
	state_from_mix_locked(mix, &state);
	const char *stored =
		master_mix_presets_add(&mix->presets, name, &state);
	if (stored) {
		mix->preset_cursor = master_mix_presets_find(&mix->presets,
							     name);
		mix->revision++;
	}
	pthread_mutex_unlock(&mix->ctrl_mutex);
	return stored != NULL;
}

bool master_mix_delete_preset(size_t index)
{
	struct master_mix *mix = &g_mix;
	pthread_mutex_lock(&mix->ctrl_mutex);
	const bool ok = master_mix_presets_remove(&mix->presets, index);
	if (ok) {
		if ((int)index < mix->preset_cursor)
			mix->preset_cursor--;
		if (mix->preset_cursor >= (int)mix->presets.count)
			mix->preset_cursor = mix->presets.count
						   ? (int)mix->presets.count - 1
						   : 0;
		mix->revision++;
	}
	pthread_mutex_unlock(&mix->ctrl_mutex);
	return ok;
}

bool master_mix_apply_preset(size_t index)
{
	struct master_mix *mix = &g_mix;
	if (!mix->active)
		return false;
	pthread_mutex_lock(&mix->ctrl_mutex);
	if (index >= mix->presets.count) {
		pthread_mutex_unlock(&mix->ctrl_mutex);
		return false;
	}
	state_to_mix_locked(mix, &mix->presets.items[index].state, false);
	mix->preset_cursor = (int)index;
	pthread_mutex_unlock(&mix->ctrl_mutex);
	if (mix->trim_mode) {
		trim_apply_all(mix);
		trim_sync_sources(mix);
	}
	return true;
}

void master_mix_hotkey_toggle_mute(void)
{
	struct master_mix *mix = &g_mix;
	if (!mix->active)
		return;
	pthread_mutex_lock(&mix->ctrl_mutex);
	mix->muted = !mix->muted;
	mix->revision++;
	pthread_mutex_unlock(&mix->ctrl_mutex);
}

void master_mix_hotkey_step_preset(int direction)
{
	struct master_mix *mix = &g_mix;
	if (!mix->active)
		return;
	pthread_mutex_lock(&mix->ctrl_mutex);
	if (mix->presets.count > 0) {
		int index = mix->preset_cursor;
		if (direction < 0)
			index = (index <= 0 ? (int)mix->presets.count : index) - 1;
		else
			index = (index + 1) % (int)mix->presets.count;
		state_to_mix_locked(mix, &mix->presets.items[index].state,
				    false);
		mix->preset_cursor = index;
	}
	pthread_mutex_unlock(&mix->ctrl_mutex);
	if (mix->trim_mode) {
		trim_apply_all(mix);
		trim_sync_sources(mix);
	}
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

/* Is a device id part of the current device list?
 *
 * The profile can outlive the endpoint it names: Windows hands out a new
 * endpoint id when a device is re-plugged into another port or its driver is
 * reinstalled, a Bluetooth headset gets a new id when it is paired again, and a
 * PulseAudio sink changes its name with the device. Opening such an id fails
 * with "device not found" (WASAPI: 0x80070490) - a failure that trying again
 * cannot fix, because the device is not there.
 *
 * The answer feeds master_mix_device_load_action(): a selection whose device is
 * missing is kept and opened later instead of being dropped. */
struct device_lookup {
	const char *id;
	bool found;
	size_t count;
};

static bool device_lookup_cb(void *data, const char *name, const char *id)
{
	struct device_lookup *lookup = data;
	UNUSED_PARAMETER(name);

	lookup->count++;
	if (id && strcmp(lookup->id, id) == 0) {
		lookup->found = true;
		return false;
	}
	return true;
}

/**
 * Looks @p device_id up in the current device list. @p enumeration_ok tells the
 * caller whether the list was usable at all: an empty list proves nothing (the
 * audio server may not be up yet, e.g. PulseAudio early after startup), and a
 * missing id must not throw away a selection in that case.
 */
static bool output_device_exists(const char *device_id, bool *enumeration_ok)
{
	if (!device_id || !*device_id)
		return false;
	/* "default" is not an endpoint: it is resolved when it is opened. */
	if (strcmp(device_id, "default") == 0)
		return true;

	struct device_lookup lookup = {device_id, false, 0};
	obs_enum_audio_monitoring_devices(device_lookup_cb, &lookup);
	if (enumeration_ok)
		*enumeration_ok = lookup.count > 0;
	return lookup.found;
}

/* Swaps in a new output (NULL stops the device output). UI thread only: the
 * pointer is swapped under outputs_mutex, which waits for an audio block that
 * is still writing to the old output, and the old output is destroyed after
 * the lock is released, so the audio thread never closes a device. */
static void output_device_install(struct master_mix *mix,
				  struct master_mix_output *next)
{
	pthread_mutex_lock(&mix->outputs_mutex);
	pthread_mutex_lock(&mix->ctrl_mutex);
	struct master_mix_output *previous = mix->output;
	mix->output = next;
	pthread_mutex_unlock(&mix->ctrl_mutex);
	pthread_mutex_unlock(&mix->outputs_mutex);

	master_mix_output_destroy(previous);
}

/* Extra per-track monitor outputs. Same ownership rule as the main output. */
static void send_slot_install(struct master_mix *mix, size_t index,
			      struct master_mix_output *output, int track,
			      float gain)
{
	pthread_mutex_lock(&mix->outputs_mutex);
	pthread_mutex_lock(&mix->ctrl_mutex);
	struct master_mix_output *previous = mix->send_slots[index].output;
	mix->send_slots[index].output = output;
	mix->send_slots[index].track = track;
	mix->send_slots[index].gain = gain;
	pthread_mutex_unlock(&mix->ctrl_mutex);
	pthread_mutex_unlock(&mix->outputs_mutex);

	master_mix_output_destroy(previous);
}

/* True when no output (main or send) is waiting for its device or retrying. */
static bool send_outputs_healthy(const struct master_mix *mix)
{
	if (mix->output_device_pending || mix->output_device_open_retry)
		return false;
	for (size_t i = 0; i < MASTER_MIX_MAX_MONITOR_OUTPUTS; i++) {
		if (mix->send_retry[i])
			return false;
	}
	return true;
}

/* Clears the device error once every output is healthy again. */
static void send_outputs_refresh_status(struct master_mix *mix)
{
	if (send_outputs_healthy(mix))
		status_clear_topic(STATUS_TOPIC_DEVICE);
}

static void send_bump_revision(struct master_mix *mix)
{
	pthread_mutex_lock(&mix->ctrl_mutex);
	mix->revision++;
	pthread_mutex_unlock(&mix->ctrl_mutex);
}

/* Opens one send's output and installs it. Other sends are not touched.
 * Covers a single list change and one step of a full rebuild. UI thread only. */
static void send_slot_open(struct master_mix *mix, size_t i)
{
	struct master_mix_output *output = NULL;
	const bool used = i < mix->monitor_output_count;
	const char *device = used ? mix->monitor_outputs[i].device : "";
	if (used && *device) {
		output = master_mix_output_create(device);
		if (!output) {
			blog(LOG_WARNING,
			     "[Master Audio Mix] failed to open monitor output "
			     "'%s'; retrying",
			     device);
			report_status(MASTER_MIX_STATUS_ERROR,
				      STATUS_TOPIC_DEVICE,
				      MASTER_MIX_STATUS_MESSAGE_DEVICE_FAILED,
				      device, NULL, 0);
			mix->send_retry[i] = true;
			mix->send_failure_reported[i] = true;
			mix->send_checked[i] = os_gettime_ns();
		} else {
			mix->send_retry[i] = false;
			mix->send_failure_reported[i] = false;
		}
	} else {
		mix->send_retry[i] = false;
		mix->send_failure_reported[i] = false;
	}
	send_slot_install(mix, i, output,
			  used ? mix->monitor_outputs[i].track : 0,
			  used ? mix->monitor_outputs[i].gain : 1.0f);
}

/* Opens one output per configured send. Called from the UI thread on a profile
 * load, where the whole send list changes. */
static void send_slots_rebuild(struct master_mix *mix)
{
	for (size_t i = 0; i < MASTER_MIX_MAX_MONITOR_OUTPUTS; i++)
		send_slot_open(mix, i);
	send_outputs_refresh_status(mix);
	send_bump_revision(mix);
}

size_t master_mix_get_monitor_outputs(struct master_mix_monitor_output *out,
				      size_t max)
{
	struct master_mix *mix = &g_mix;
	pthread_mutex_lock(&mix->ctrl_mutex);
	const size_t total = mix->monitor_output_count;
	if (out && max > 0) {
		const size_t count = total < max ? total : max;
		for (size_t i = 0; i < count; i++)
			out[i] = mix->monitor_outputs[i];
	}
	pthread_mutex_unlock(&mix->ctrl_mutex);
	return total;
}

bool master_mix_add_monitor_output(const char *device_id, int track,
				   float gain)
{
	struct master_mix *mix = &g_mix;
	if (!mix->active || mix->monitor_output_count >=
				   MASTER_MIX_MAX_MONITOR_OUTPUTS)
		return false;
	const char *device = device_id ? device_id : "";
	if (strlen(device) >= MASTER_MIX_MONITOR_DEVICE_MAX)
		return false;
	struct master_mix_monitor_output *cfg =
		&mix->monitor_outputs[mix->monitor_output_count];
	memset(cfg, 0, sizeof(*cfg));
	snprintf(cfg->device, sizeof(cfg->device), "%s", device);
	cfg->track = track < 0 ? 0 : (track >= MASTER_MIX_MAX_TRACKS
						      ? MASTER_MIX_MAX_TRACKS - 1
						      : track);
	cfg->gain = master_mix_track_gain_clamp(gain);
	mix->monitor_output_count++;
	send_slot_open(mix, mix->monitor_output_count - 1);
	send_outputs_refresh_status(mix);
	send_bump_revision(mix);
	return true;
}

bool master_mix_update_monitor_output(size_t index, const char *device_id,
				      int track, float gain)
{
	struct master_mix *mix = &g_mix;
	if (!mix->active || index >= mix->monitor_output_count)
		return false;
	const char *device = device_id ? device_id : "";
	if (strlen(device) >= MASTER_MIX_MONITOR_DEVICE_MAX)
		return false;
	struct master_mix_monitor_output *cfg = &mix->monitor_outputs[index];
	const bool device_changed = strcmp(cfg->device, device) != 0;
	snprintf(cfg->device, sizeof(cfg->device), "%s", device);
	cfg->track = track < 0 ? 0 : (track >= MASTER_MIX_MAX_TRACKS
						      ? MASTER_MIX_MAX_TRACKS - 1
						      : track);
	cfg->gain = master_mix_track_gain_clamp(gain);
	if (device_changed) {
		/* Only this send is reopened; the other sends keep their outputs. */
		send_slot_open(mix, index);
		send_outputs_refresh_status(mix);
		send_bump_revision(mix);
	} else {
		pthread_mutex_lock(&mix->ctrl_mutex);
		mix->send_slots[index].track = cfg->track;
		mix->send_slots[index].gain = cfg->gain;
		mix->revision++;
		pthread_mutex_unlock(&mix->ctrl_mutex);
	}
	return true;
}

bool master_mix_remove_monitor_output(size_t index)
{
	struct master_mix *mix = &g_mix;
	if (!mix->active || index >= mix->monitor_output_count)
		return false;
	/* Shift the remaining sends in place and close only the removed output;
	 * the later sends keep their open outputs. */
	pthread_mutex_lock(&mix->outputs_mutex);
	pthread_mutex_lock(&mix->ctrl_mutex);
	struct master_mix_output *removed = mix->send_slots[index].output;
	for (size_t i = index; i + 1 < mix->monitor_output_count; i++) {
		mix->monitor_outputs[i] = mix->monitor_outputs[i + 1];
		mix->send_slots[i] = mix->send_slots[i + 1];
		mix->send_retry[i] = mix->send_retry[i + 1];
		mix->send_failure_reported[i] = mix->send_failure_reported[i + 1];
		mix->send_checked[i] = mix->send_checked[i + 1];
	}
	mix->monitor_output_count--;
	memset(&mix->monitor_outputs[mix->monitor_output_count], 0,
	       sizeof(mix->monitor_outputs[0]));
	memset(&mix->send_slots[mix->monitor_output_count], 0,
	       sizeof(mix->send_slots[0]));
	mix->send_retry[mix->monitor_output_count] = false;
	mix->send_failure_reported[mix->monitor_output_count] = false;
	mix->send_checked[mix->monitor_output_count] = 0;
	mix->revision++;
	pthread_mutex_unlock(&mix->ctrl_mutex);
	pthread_mutex_unlock(&mix->outputs_mutex);
	master_mix_output_destroy(removed);
	send_outputs_refresh_status(mix);
	return true;
}

/* The device stopped working while it was in use.
 *
 * The backend notices that on the audio thread (WASAPI reports
 * AUDCLNT_E_DEVICE_INVALIDATED for an endpoint that was unplugged or disabled,
 * a PulseAudio stream leaves READY when its sink disappears) and latches it in
 * the output, because nothing on the audio path may open a device. Here it
 * becomes the same state as a selection that is not connected: the id stays,
 * the status line says why nothing is playing, and output_device_retry() opens
 * the device again once it is back. */
static void output_device_lost(struct master_mix *mix)
{
	const char *id = mix->output_device_id ? mix->output_device_id : "";

	blog(LOG_WARNING,
	     "[Master Audio Mix] output device '%s' stopped working "
	     "(unplugged, disabled, or the audio service restarted); keeping "
	     "the selection and reopening it when it is back",
	     id);

	/* Stop writing to it now: every further block would only be another
	 * failed call. Retired, not destroyed - the audio thread may still be
	 * inside a write on it. */
	output_device_install(mix, NULL);

	mix->output_device_open_retry = true;
	mix->output_device_open_attempts = 0;
	mix->output_device_checked = os_gettime_ns();

	report_status(MASTER_MIX_STATUS_WARNING, STATUS_TOPIC_DEVICE,
		      MASTER_MIX_STATUS_MESSAGE_DEVICE_LOST, id, NULL, 0);
	/* The lost message is what the user sees now; a retry that fails after
	 * all is a different state and may say so once. */
	mix->output_device_failure_reported = false;
}

/* A selection that waits for its device looks at the device list again. */
static void output_device_check_missing(struct master_mix *mix)
{
	bool list_known = false;
	if (!output_device_exists(mix->output_device_id, &list_known) ||
	    !list_known)
		return;

	/* Back. The id is copied because the setter frees and replaces the
	 * stored string; clearing the flag first keeps a failed open (the
	 * endpoint is there but busy) from waiting silently forever - it turns
	 * into a retried open instead. */
	char *id = bstrdup(mix->output_device_id);
	blog(LOG_INFO,
	     "[Master Audio Mix] output device '%s' is connected again; "
	     "opening it",
	     id);
	mix->output_device_pending = false;
	master_mix_set_output_device(id);
	bfree(id);
}

/* A selection whose open failed is tried again.
 *
 * Called at most once per master_mix_device_open_retry_delay_ns(), because
 * opening a device is expensive (driver init, format negotiation) and a busy
 * endpoint may take a while to free up. */
static void output_device_retry_failed(struct master_mix *mix)
{
	const char *id = mix->output_device_id;
	if (!id || !*id) {
		mix->output_device_open_retry = false;
		mix->output_device_open_attempts = 0;
		return;
	}

	/* It may have been unplugged in the meantime: then waiting for it is the
	 * right answer, and the dock's "not connected" entry shows why nothing
	 * is playing. */
	bool list_known = false;
	const bool found = output_device_exists(id, &list_known);
	if (!found && list_known) {
		blog(LOG_INFO,
		     "[Master Audio Mix] output device '%s' is gone while being "
		     "retried; waiting for it",
		     id);
		mix->output_device_open_retry = false;
		mix->output_device_open_attempts = 0;
		mix->output_device_pending = true;
		mix->output_device_checked = os_gettime_ns();
		report_status(MASTER_MIX_STATUS_WARNING, STATUS_TOPIC_DEVICE,
			      MASTER_MIX_STATUS_MESSAGE_DEVICE_MISSING, id, NULL,
			      0);
		mix->output_device_failure_reported = false;
		return;
	}

	struct master_mix_output *next = master_mix_output_create(id);
	if (!next) {
		/* The backend already logged why. Count the failure; the delay for
		 * the next attempt grows with the count. */
		mix->output_device_open_attempts++;
		blog(LOG_DEBUG,
		     "[Master Audio Mix] output device '%s' still cannot be "
		     "opened (attempt %u)",
		     id, mix->output_device_open_attempts + 1);
		/* Only a state change is news. Re-posting the same failure on
		 * every retry would bring back a status message the user just
		 * dismissed, and the retry runs for as long as the session. */
		if (!mix->output_device_failure_reported) {
			report_status(MASTER_MIX_STATUS_ERROR, STATUS_TOPIC_DEVICE,
				      MASTER_MIX_STATUS_MESSAGE_DEVICE_FAILED, id, NULL,
				      0);
			mix->output_device_failure_reported = true;
		}
		return;
	}

	blog(LOG_INFO,
	     "[Master Audio Mix] output device '%s' opened after %u failed "
	     "attempt(s)",
	     id, mix->output_device_open_attempts + 1);

	mix->output_device_open_retry = false;
	mix->output_device_open_attempts = 0;
	mix->output_device_checked = 0;
	mix->output_device_failure_reported = false;
	status_clear_topic(STATUS_TOPIC_DEVICE);

	output_device_install(mix, next);
}

/* Keeps the direct device output alive.
 *
 * Called from master_mix_device_tick(), i.e. from the module's timer on the UI
 * thread: a device that was missing at startup, an endpoint that was busy when
 * it was selected and one that disappeared while it was playing all come back
 * without the user having to pick the device again - and without the dock being
 * open, which is what used to be the only thing that ever called this. Both
 * looking at the device list and opening a device are throttled (see
 * master-mix-device.h): neither is free, and a device that is not there will
 * not appear within a few milliseconds either. */
static void output_device_retry(struct master_mix *mix)
{
	/* Loss is detected on the audio thread and latched in the output; this
	 * is the first place that sees it, and it happens at most once per
	 * output (the dead one is replaced right away). */
	if (mix->output && master_mix_output_lost(mix->output)) {
		output_device_lost(mix);
		return;
	}

	if (!mix->output_device_pending && !mix->output_device_open_retry)
		return;

	const uint64_t now = os_gettime_ns();
	const uint64_t interval =
		mix->output_device_pending
			? MASTER_MIX_DEVICE_RETRY_INTERVAL_NS
			: master_mix_device_open_retry_delay_ns(
				  mix->output_device_open_attempts);
	if (!master_mix_device_retry_due(now, mix->output_device_checked,
					 interval))
		return;
	mix->output_device_checked = now;

	if (mix->output_device_pending)
		output_device_check_missing(mix);
	else
		output_device_retry_failed(mix);
}

void master_mix_set_output_device(const char *device_id)
{
	struct master_mix *mix = &g_mix;
	if (!mix->active)
		return;

	const char *want = device_id ? device_id : "";
	const char *have = mix->output_device_id ? mix->output_device_id : "";
	/* Nothing to do for the same selection - unless it is not actually
	 * open. A device that could not be opened stays selected (its id is what
	 * the profile stores and what the status line names) but has no output
	 * object. Picking it again is then a manual retry: it does not wait for
	 * the automatic one (see output_device_retry_failed), so it has to get
	 * past this check. */
	if (strcmp(want, have) == 0 && (!*want || mix->output))
		return;

	bfree(mix->output_device_id);
	mix->output_device_id = bstrdup(want);
	/* A new selection replaces whatever was waiting for its device or being
	 * retried. A failure of the new selection is news again, even when it is
	 * the same device the user just re-picked. */
	mix->output_device_pending = false;
	mix->output_device_open_retry = false;
	mix->output_device_open_attempts = 0;
	mix->output_device_failure_reported = false;
	mix->output_device_checked = 0;

	/* Is the device part of the current list? A persisted id whose device is
	 * gone must keep the selection and wait for it, not fail the open (see
	 * master_mix_device_load_action). */
	bool list_known = false;
	const bool found = output_device_exists(want, &list_known);

	struct master_mix_output *next = NULL;
	if (master_mix_device_load_action(want, list_known, found) ==
	    MASTER_MIX_DEVICE_LOAD_WAIT) {
		/* The device is not connected (unplugged, or a new endpoint id
		 * after a re-plug / driver reinstall). Keep the selection: the id
		 * stays in the profile and the dock lists it as not connected,
		 * while output_device_retry() opens it once it is back. Opening
		 * it now would only fail with "not found". */
		mix->output_device_pending = true;
		mix->output_device_checked = os_gettime_ns();
		blog(LOG_INFO,
		     "[Master Audio Mix] output device '%s' is not connected; "
		     "keeping the selection until it is",
		     want);
		report_status(MASTER_MIX_STATUS_WARNING, STATUS_TOPIC_DEVICE,
			      MASTER_MIX_STATUS_MESSAGE_DEVICE_MISSING, want,
			      NULL, 0);
	} else if (strlen(want)) {
		/* Create first, then swap once: the audio thread never sees a
		 * NULL gap, and it keeps writing to the previous output until its
		 * next block. That output is destroyed by the audio thread, not
		 * here - it may still be in the middle of a write.
		 *
		 * Creating the output also opens the device, which can take a long
		 * time - deliberately here on the UI thread, never in the audio
		 * callback (see master-mix-output.h). */
		next = master_mix_output_create(want);
		if (!next) {
			/* The backend could not open it and logged why; say it in
			 * the dock as well, because that is where the user is
			 * looking when the audio just stays silent. */
			blog(LOG_WARNING,
			     "[Master Audio Mix] failed to create device "
			     "output for '%s'",
			     want);
			report_status(MASTER_MIX_STATUS_ERROR, STATUS_TOPIC_DEVICE,
				      MASTER_MIX_STATUS_MESSAGE_DEVICE_FAILED, want,
				      NULL, 0);
			mix->output_device_failure_reported = true;
			/* A busy endpoint (another application holds it in
			 * exclusive mode, a driver still initialising) is the common
			 * reason, and it can free up at any moment: keep the
			 * selection and repeat the open with a growing delay
			 * instead of asking the user to pick the device again. */
			mix->output_device_open_retry = true;
			mix->output_device_open_attempts = 0;
			mix->output_device_checked = os_gettime_ns();
		} else {
			/* The previous failure was about a device; a device
			 * that opened now makes that message stale. */
			mix->output_device_failure_reported = false;
			status_clear_topic(STATUS_TOPIC_DEVICE);
		}
	}

	output_device_install(mix, next);
}

const char *master_mix_get_output_device(void)
{
	struct master_mix *mix = &g_mix;
	return mix->output_device_id ? mix->output_device_id : "";
}

bool master_mix_output_device_pending(void)
{
	return g_mix.output_device_pending;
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

		/* The journal has to be on disk before OBS can save a scene
		 * with the trimmed volumes, so write it right away instead of
		 * waiting for the periodic sync (save_settings captures it). */
		master_mix_save_settings();

		const int tracked = (int)master_mix_trim_count(&mix->trim);
		blog(LOG_INFO,
		     "[Master Audio Mix] trim all sources enabled "
		     "(%d source(s), gain %.2f)",
		     tracked, mix->gain);
		/* Silently doing nothing is the worst outcome of the switch: say
		 * so where the user is looking. */
		if (tracked == 0)
			report_status(MASTER_MIX_STATUS_WARNING,
				      STATUS_TOPIC_TRIM,
				      MASTER_MIX_STATUS_MESSAGE_TRIM_NO_SOURCES,
				      NULL, NULL, 0);
	} else {
		/* A deliberate disable restores the faders, so the journal is
		 * no longer needed - clear it and persist that. */
		trim_restore_all(mix);
		master_mix_journal_clear(&mix->journal);
		status_clear_topic(STATUS_TOPIC_TRIM);
		master_mix_save_settings();
		blog(LOG_INFO,
		     "[Master Audio Mix] trim all sources disabled "
		     "(volumes restored)");
	}
}

bool master_mix_get_trim_mode(void)
{
	return g_mix.trim_mode;
}

void master_mix_restore_trim_volumes(void)
{
	struct master_mix *mix = &g_mix;
	if (!mix->active || !mix->trim_mode)
		return;

	/* Best effort only: OBS has already written the scene collection by
	 * the time this runs, so what actually fixes the saved volumes is the
	 * journal repair on the next start. The journal is therefore kept. */
	trim_restore_all(mix);
	blog(LOG_INFO,
	     "[Master Audio Mix] trim all sources restored in memory "
	     "(saved scene volumes are repaired on the next start)");
}

void master_mix_prepare_scene_collection_switch(void)
{
	struct master_mix *mix = &g_mix;
	if (!mix->active || !mix->trim_mode)
		return;

	/* OBS announces the switch and saves the outgoing collection right
	 * afterwards (ChangeSceneCollection: OnEvent(CHANGING), then
	 * SaveProjectNow), so this is the last moment at which that file can
	 * still be written with the user's own volumes. Restoring here is what
	 * fixes the volumes in it; a journal repair on the next start could
	 * only do it for the sources the next start happens to load.
	 *
	 * The mode ends with the collection, exactly like on a profile switch:
	 * the tracked base volumes belong to sources the switch destroys. The
	 * journal is cleared for the same reason - its entries describe those
	 * sources, and after the restore there is nothing left for them to
	 * repair. Keeping them would apply a stale snapshot over faders the
	 * user may move in the next collection. */
	const size_t live = master_mix_trim_count(&mix->trim);
	trim_restore_all(mix);
	master_mix_journal_clear(&mix->journal);
	mix->journal_dirty = false;
	master_mix_save_settings();

	blog(LOG_INFO,
	     "[Master Audio Mix] trim all sources: scene collection switch, "
	     "restored the faders of %d source(s)",
	     (int)live);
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
	 * at ~1 Hz (UI thread only). Device housekeeping is *not* done here:
	 * that has to keep running when the dock is closed, see
	 * master_mix_device_tick(). */
	trim_sync_if_due(mix);
	/* Keep the stream mix routing in sync with OBS' profile config even
	 * when the dock is open (the module timer also calls this). */
	stream_refresh_from_obs(mix, false);

	pthread_mutex_lock(&mix->levels_mutex);
	*out = mix->levels;
	pthread_mutex_unlock(&mix->levels_mutex);
}

/* Bus recorder
 *
 * The writer thread runs OBS-free in master-mix-recorder.c. This glue owns
 * the lifetime: start() creates the recorder and installs it on the audio
 * thread under outputs_mutex, stop() detaches it under the same lock and only
 * then joins the writer thread. The audio thread therefore never touches a
 * destroyed recorder, and the UI thread never waits for the disk while the
 * audio callback is blocked. */

static struct master_mix_recorder *recorder_detach(struct master_mix *mix)
{
	pthread_mutex_lock(&mix->outputs_mutex);
	struct master_mix_recorder *recorder = mix->recorder;
	mix->recorder = NULL;
	pthread_mutex_unlock(&mix->outputs_mutex);
	mix->record_path[0] = '\0';
	return recorder;
}

/* Stops, finalizes and frees a detached recorder. Reports the write failure
 * on the status line when the writer failed; a clean stop clears the active
 * recording message. */
static void recorder_finish(struct master_mix_recorder *recorder)
{
	if (!recorder)
		return;
	master_mix_recorder_stop(recorder);
	char path[MASTER_MIX_RECORDER_PATH_MAX];
	snprintf(path, sizeof(path), "%s", master_mix_recorder_path(recorder));

	enum master_mix_recorder_error error = MASTER_MIX_RECORDER_ERROR_NONE;
	const bool failed = master_mix_recorder_failed(recorder, &error);
	const unsigned long long frames =
		(unsigned long long)master_mix_recorder_frames(recorder);
	const unsigned long long dropped =
		(unsigned long long)master_mix_recorder_dropped_frames(recorder);

	if (failed && error == MASTER_MIX_RECORDER_ERROR_SIZE_LIMIT) {
		blog(LOG_WARNING,
		     "[Master Audio Mix] recording to '%s' stopped at the "
		     "WAV 4 GB size limit (%llu frame(s) written, %llu "
		     "dropped)",
		     path, frames, dropped);
		report_status(MASTER_MIX_STATUS_WARNING, STATUS_TOPIC_RECORDER,
			      MASTER_MIX_STATUS_MESSAGE_RECORDER_SIZE_LIMIT,
			      path, NULL, 0);
	} else if (failed) {
		blog(LOG_WARNING,
		     "[Master Audio Mix] recording to '%s' stopped: "
		     "write failed (error %d, %llu frame(s) written, %llu "
		     "dropped)",
		     path, (int)error, frames, dropped);
		report_status(MASTER_MIX_STATUS_ERROR, STATUS_TOPIC_RECORDER,
			      MASTER_MIX_STATUS_MESSAGE_RECORDER_WRITE_FAILED,
			      path, NULL, 0);
	} else {
		blog(LOG_INFO,
		     "[Master Audio Mix] recording stopped: '%s' (%llu "
		     "frame(s), %llu dropped)",
		     path, frames, dropped);
		status_clear_topic(STATUS_TOPIC_RECORDER);
	}
	master_mix_recorder_destroy(recorder);
}

static void recorder_poll(struct master_mix *mix)
{
	if (!mix->recorder)
		return;

	/* The writer may have split the recording into a new file; publish the
	 * new active path so the dock follows it. */
	char path[MASTER_MIX_RECORDER_PATH_MAX];
	master_mix_recorder_copy_path(mix->recorder, path, sizeof(path));
	if (path[0] && strcmp(path, mix->record_path) != 0) {
		memcpy(mix->record_path, path, sizeof(mix->record_path));
		blog(LOG_INFO, "[Master Audio Mix] recording split to '%s'",
		     mix->record_path);
		status_update_recorder_path(mix->record_path);
	}

	if (!master_mix_recorder_failed(mix->recorder, NULL))
		return;
	/* Detach first so the audio thread stops pushing; the writer already
	 * stopped on its error. finish() reports the failure and finalizes the
	 * WAV with the sizes of the bytes that reached the file. */
	struct master_mix_recorder *recorder = recorder_detach(mix);
	recorder_finish(recorder);
}

static void recorder_shutdown(struct master_mix *mix)
{
	struct master_mix_recorder *recorder = recorder_detach(mix);
	if (recorder) {
		master_mix_recorder_stop(recorder);
		char path[MASTER_MIX_RECORDER_PATH_MAX];
		snprintf(path, sizeof(path), "%s",
			 master_mix_recorder_path(recorder));
		blog(LOG_INFO,
		     "[Master Audio Mix] recorder closed on shutdown: '%s' "
		     "(%llu frame(s))",
		     path,
		     (unsigned long long)master_mix_recorder_frames(recorder));
		master_mix_recorder_destroy(recorder);
	}
	status_clear_topic(STATUS_TOPIC_RECORDER);
}

void master_mix_set_record_dir(const char *path)
{
	struct master_mix *mix = &g_mix;
	if (!mix->active)
		return;
	char *copy = (path && *path) ? bstrdup(path) : NULL;
	bfree(mix->record_dir);
	mix->record_dir = copy;
}

const char *master_mix_get_record_dir(void)
{
	return g_mix.record_dir ? g_mix.record_dir : "";
}

void master_mix_set_record_format(int format)
{
	struct master_mix *mix = &g_mix;
	if (!mix->active)
		return;
	if (format < MASTER_MIX_RECORD_FORMAT_FLOAT32)
		format = MASTER_MIX_RECORD_FORMAT_FLOAT32;
	if (format > MASTER_MIX_RECORD_FORMAT_PCM16)
		format = MASTER_MIX_RECORD_FORMAT_PCM16;
	mix->record_format = format;
}

int master_mix_get_record_format(void)
{
	return g_mix.record_format;
}

bool master_mix_is_recording(void)
{
	return g_mix.active && g_mix.recorder != NULL;
}

const char *master_mix_get_record_path(void)
{
	return g_mix.active ? g_mix.record_path : "";
}

bool master_mix_record_start(void)
{
	struct master_mix *mix = &g_mix;
	if (!mix->active)
		return false;
	if (mix->recorder)
		return true;

	const char *dir = mix->record_dir ? mix->record_dir : "";
	enum master_mix_recorder_error error = MASTER_MIX_RECORDER_ERROR_NONE;
	char path[MASTER_MIX_RECORDER_PATH_MAX];
	path[0] = '\0';
	struct master_mix_recorder *recorder = master_mix_recorder_start(
		dir, mix->sample_rate, (unsigned)mix->channels,
		(enum master_mix_wav_format)mix->record_format, &error, path,
		sizeof(path));
	if (!recorder) {
		const char *detail = path[0] ? path : dir;
		if (error == MASTER_MIX_RECORDER_ERROR_FOLDER_MISSING) {
			blog(LOG_WARNING,
			     "[Master Audio Mix] recorder: folder '%s' does not "
			     "exist",
			     detail);
			report_status(MASTER_MIX_STATUS_ERROR,
				      STATUS_TOPIC_RECORDER,
				      MASTER_MIX_STATUS_MESSAGE_RECORDER_FOLDER_MISSING,
				      detail, NULL, 0);
		} else {
			blog(LOG_WARNING,
			     "[Master Audio Mix] recorder: could not create '%s'",
			     detail);
			report_status(MASTER_MIX_STATUS_ERROR,
				      STATUS_TOPIC_RECORDER,
				      MASTER_MIX_STATUS_MESSAGE_RECORDER_OPEN_FAILED,
				      detail, NULL, 0);
		}
		return false;
	}

	memcpy(mix->record_path, path, sizeof(mix->record_path));
	pthread_mutex_lock(&mix->outputs_mutex);
	mix->recorder = recorder;
	pthread_mutex_unlock(&mix->outputs_mutex);

	blog(LOG_INFO,
	     "[Master Audio Mix] recording to '%s' (%u Hz, %d channel(s), "
	     "format %d)",
	     path, mix->sample_rate, mix->channels, mix->record_format);
	report_status(MASTER_MIX_STATUS_INFO, STATUS_TOPIC_RECORDER,
		      MASTER_MIX_STATUS_MESSAGE_RECORDER_ACTIVE, path, NULL, 0);
	return true;
}

void master_mix_record_stop(void)
{
	struct master_mix *mix = &g_mix;
	if (!mix->active)
		return;
	struct master_mix_recorder *recorder = recorder_detach(mix);
	if (!recorder)
		return;
	/* Make the status line follow the click immediately; the writer thread
	 * may take a moment to drain and close the file. */
	status_clear_topic(STATUS_TOPIC_RECORDER);
	recorder_finish(recorder);
}

void master_mix_device_tick(void)
{
	struct master_mix *mix = &g_mix;

	/* UI thread, from the module's timer. Guarded because the timer outlives
	 * the frontend: OBS may exit (or the module be unloaded) between two
	 * ticks, and every field this touches belongs to the initialised bus. */
	if (!mix->active)
		return;

	/* Stop a recording whose writer thread hit a write error; the audio
	 * path keeps running and the status line reports the failure. */
	recorder_poll(mix);

	output_device_retry(mix);

	/* Per-track monitor outputs: notice a lost device, and retry a device
	 * that could not be opened, at most once a second each. */
	const uint64_t send_now = os_gettime_ns();
	for (size_t i = 0; i < mix->monitor_output_count &&
			    i < MASTER_MIX_MAX_MONITOR_OUTPUTS;
	     i++) {
		const char *device = mix->monitor_outputs[i].device;
		if (!*device)
			continue;
		pthread_mutex_lock(&mix->ctrl_mutex);
		struct master_mix_output *slot = mix->send_slots[i].output;
		pthread_mutex_unlock(&mix->ctrl_mutex);

		if (slot && master_mix_output_lost(slot)) {
			blog(LOG_WARNING,
			     "[Master Audio Mix] monitor output '%s' stopped "
			     "working; reopening it when it is back",
			     device);
			send_slot_install(mix, i, NULL,
					  mix->monitor_outputs[i].track,
					  mix->monitor_outputs[i].gain);
			mix->send_retry[i] = true;
			mix->send_failure_reported[i] = false;
			mix->send_checked[i] = send_now;
			report_status(MASTER_MIX_STATUS_WARNING,
				      STATUS_TOPIC_DEVICE,
				      MASTER_MIX_STATUS_MESSAGE_DEVICE_LOST, device,
				      NULL, 0);
			slot = NULL;
		}
		if (!slot && mix->send_retry[i] &&
		    master_mix_device_retry_due(
			    send_now, mix->send_checked[i],
			    MASTER_MIX_DEVICE_RETRY_INTERVAL_NS)) {
			mix->send_checked[i] = send_now;
			struct master_mix_output *next =
				master_mix_output_create(device);
			if (next) {
				send_slot_install(mix, i, next,
						  mix->monitor_outputs[i].track,
						  mix->monitor_outputs[i].gain);
				mix->send_retry[i] = false;
				mix->send_failure_reported[i] = false;
				blog(LOG_INFO,
				     "[Master Audio Mix] monitor output '%s' "
				     "opened",
				     device);
				if (send_outputs_healthy(mix))
					status_clear_topic(STATUS_TOPIC_DEVICE);
			} else if (!mix->send_failure_reported[i]) {
				report_status(MASTER_MIX_STATUS_ERROR,
					      STATUS_TOPIC_DEVICE,
					      MASTER_MIX_STATUS_MESSAGE_DEVICE_FAILED,
					      device, NULL, 0);
				mix->send_failure_reported[i] = true;
			}
		}
	}

	/* Another place that keeps the stream mix routing in sync with OBS'
	 * profile config even with the dock closed. */
	stream_refresh_from_obs(mix, false);

	/* Independent of the dock, so the OBS log gets the loop warning in a
	 * session whose dock was never opened. */
	monitor_loop_check(mix, false);
}

void master_mix_clear_status(void)
{
	pthread_mutex_lock(&g_status_mutex);
	g_status.kind = MASTER_MIX_STATUS_INFO;
	g_status.message = MASTER_MIX_STATUS_MESSAGE_NONE;
	g_status.detail[0] = '\0';
	memset(g_status.values, 0, sizeof(g_status.values));
	g_status_topic = STATUS_TOPIC_NONE;
	pthread_mutex_unlock(&g_status_mutex);
}

bool master_mix_get_status(struct master_mix_status *out)
{
	if (!out)
		return false;

	pthread_mutex_lock(&g_status_mutex);
	*out = g_status;
	pthread_mutex_unlock(&g_status_mutex);

	return out->message != MASTER_MIX_STATUS_MESSAGE_NONE;
}

/* Settings persistence (per OBS profile) */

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

/* Serialises one mixer state into an obs_data object (the same keys the
 * top-level settings use and every preset item reuses). */
static void state_write_to_obs_data(obs_data_t *data,
				    const struct master_mix_state *state)
{
	obs_data_set_double(data, "gain", (double)state->gain);
	obs_data_set_double(data, "monitor_gain", (double)state->monitor_gain);
	obs_data_set_bool(data, "muted", state->muted);
	obs_data_set_bool(data, "limiter", state->limiter);
	obs_data_set_double(data, "limiter_threshold_db",
			    (double)state->limiter_threshold_db);
	obs_data_set_double(data, "limiter_release_ms",
			    (double)state->limiter_release_ms);
	obs_data_set_bool(data, "compressor", state->compressor);
	obs_data_set_double(data, "compressor_threshold_db",
			    (double)state->compressor_threshold_db);
	obs_data_set_double(data, "compressor_ratio",
			    (double)state->compressor_ratio);
	obs_data_set_double(data, "compressor_attack_ms",
			    (double)state->compressor_attack_ms);
	obs_data_set_double(data, "compressor_release_ms",
			    (double)state->compressor_release_ms);
	obs_data_set_bool(data, "ducking", state->ducking);
	obs_data_set_int(data, "duck_trigger_track",
			 state->duck_trigger_track);
	obs_data_set_int(data, "duck_target_track",
			 state->duck_target_track);
	obs_data_set_double(data, "duck_amount_db",
			    (double)state->duck_amount_db);

	obs_data_set_bool(data, "eq_enabled", state->eq_enabled);
	obs_data_array_t *eq_band_enabled = obs_data_array_create();
	obs_data_array_t *eq_band_frequency_hz = obs_data_array_create();
	obs_data_array_t *eq_band_gain_db = obs_data_array_create();
	obs_data_array_t *eq_band_q = obs_data_array_create();
	for (int i = 0; i < MASTER_MIX_EQ_BANDS; i++) {
		obs_data_t *item = obs_data_create();
		obs_data_set_bool(item, "v", state->eq_band_enabled[i]);
		obs_data_array_push_back(eq_band_enabled, item);
		obs_data_release(item);
		item = obs_data_create();
		obs_data_set_double(item, "v",
				    (double)state->eq_band_frequency_hz[i]);
		obs_data_array_push_back(eq_band_frequency_hz, item);
		obs_data_release(item);
		item = obs_data_create();
		obs_data_set_double(item, "v",
				    (double)state->eq_band_gain_db[i]);
		obs_data_array_push_back(eq_band_gain_db, item);
		obs_data_release(item);
		item = obs_data_create();
		obs_data_set_double(item, "v", (double)state->eq_band_q[i]);
		obs_data_array_push_back(eq_band_q, item);
		obs_data_release(item);
	}
	obs_data_set_array(data, "eq_band_enabled", eq_band_enabled);
	obs_data_set_array(data, "eq_band_frequency_hz", eq_band_frequency_hz);
	obs_data_set_array(data, "eq_band_gain_db", eq_band_gain_db);
	obs_data_set_array(data, "eq_band_q", eq_band_q);
	obs_data_array_release(eq_band_enabled);
	obs_data_array_release(eq_band_frequency_hz);
	obs_data_array_release(eq_band_gain_db);
	obs_data_array_release(eq_band_q);

	obs_data_array_t *gains = obs_data_array_create();
	obs_data_array_t *muted = obs_data_array_create();
	for (int i = 0; i < MASTER_MIX_PRESET_TRACKS; i++) {
		obs_data_t *g = obs_data_create();
		obs_data_set_double(g, "v", (double)state->track_gain[i]);
		obs_data_array_push_back(gains, g);
		obs_data_release(g);
		obs_data_t *m = obs_data_create();
		obs_data_set_bool(m, "v", state->track_muted[i]);
		obs_data_array_push_back(muted, m);
		obs_data_release(m);
	}
	obs_data_set_array(data, "track_gain", gains);
	obs_data_set_array(data, "track_muted", muted);
	obs_data_array_release(gains);
	obs_data_array_release(muted);
}

/* Reads an array of {"v": bool} entries into @p out; missing entries keep
 * their current value. */
static void read_bool_array_into(obs_data_t *data, const char *key, bool *out,
				 size_t count)
{
	obs_data_array_t *array = obs_data_get_array(data, key);
	if (!array)
		return;
	const size_t n = obs_data_array_count(array);
	for (size_t i = 0; i < n && i < count; i++) {
		obs_data_t *item = obs_data_array_item(array, i);
		out[i] = obs_data_get_bool(item, "v");
		obs_data_release(item);
	}
	obs_data_array_release(array);
}

/* Reads an array of {"v": number} entries into @p out; missing entries keep
 * their current value. */
static void read_double_array_into(obs_data_t *data, const char *key,
				   float *out, size_t count)
{
	obs_data_array_t *array = obs_data_get_array(data, key);
	if (!array)
		return;
	const size_t n = obs_data_array_count(array);
	for (size_t i = 0; i < n && i < count; i++) {
		obs_data_t *item = obs_data_array_item(array, i);
		out[i] = (float)obs_data_get_double(item, "v");
		obs_data_release(item);
	}
	obs_data_array_release(array);
}

/* Reads a state; missing keys keep their default values. */
static void state_read_from_obs_data(obs_data_t *data,
				     struct master_mix_state *state)
{
	obs_data_t *merged = obs_data_create();
	const struct master_mix_state defaults = master_mix_state_default();
	state_write_to_obs_data(merged, &defaults);
	obs_data_apply(merged, data);

	struct master_mix_state s = defaults;
	s.gain = (float)obs_data_get_double(merged, "gain");
	s.monitor_gain = (float)obs_data_get_double(merged, "monitor_gain");
	s.muted = obs_data_get_bool(merged, "muted");
	s.limiter = obs_data_get_bool(merged, "limiter");
	s.limiter_threshold_db =
		(float)obs_data_get_double(merged, "limiter_threshold_db");
	s.limiter_release_ms =
		(float)obs_data_get_double(merged, "limiter_release_ms");
	s.compressor = obs_data_get_bool(merged, "compressor");
	s.compressor_threshold_db =
		(float)obs_data_get_double(merged, "compressor_threshold_db");
	s.compressor_ratio =
		(float)obs_data_get_double(merged, "compressor_ratio");
	s.compressor_attack_ms =
		(float)obs_data_get_double(merged, "compressor_attack_ms");
	s.compressor_release_ms =
		(float)obs_data_get_double(merged, "compressor_release_ms");
	s.ducking = obs_data_get_bool(merged, "ducking");
	s.duck_trigger_track = (int)obs_data_get_int(merged,
						     "duck_trigger_track");
	s.duck_target_track = (int)obs_data_get_int(merged,
						    "duck_target_track");
	s.duck_amount_db = (float)obs_data_get_double(merged,
							"duck_amount_db");

	s.eq_enabled = obs_data_get_bool(merged, "eq_enabled");
	read_bool_array_into(merged, "eq_band_enabled", s.eq_band_enabled,
			     MASTER_MIX_EQ_BANDS);
	read_double_array_into(merged, "eq_band_frequency_hz",
			       s.eq_band_frequency_hz, MASTER_MIX_EQ_BANDS);
	read_double_array_into(merged, "eq_band_gain_db", s.eq_band_gain_db,
			       MASTER_MIX_EQ_BANDS);
	read_double_array_into(merged, "eq_band_q", s.eq_band_q,
			       MASTER_MIX_EQ_BANDS);

	obs_data_array_t *gains = obs_data_get_array(merged, "track_gain");
	if (gains) {
		const size_t n = obs_data_array_count(gains);
		for (size_t i = 0; i < n && i < MASTER_MIX_PRESET_TRACKS;
		     i++) {
			obs_data_t *item = obs_data_array_item(gains, i);
			s.track_gain[i] = (float)obs_data_get_double(item, "v");
			obs_data_release(item);
		}
		obs_data_array_release(gains);
	}
	obs_data_array_t *muted = obs_data_get_array(merged, "track_muted");
	if (muted) {
		const size_t n = obs_data_array_count(muted);
		for (size_t i = 0; i < n && i < MASTER_MIX_PRESET_TRACKS;
		     i++) {
			obs_data_t *item = obs_data_array_item(muted, i);
			s.track_muted[i] = obs_data_get_bool(item, "v");
			obs_data_release(item);
		}
		obs_data_array_release(muted);
	}

	master_mix_state_sanitize(&s);
	*state = s;
	obs_data_release(merged);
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
	struct master_mix_state state;
	state_from_mix_locked(mix, &state);
	const int meter_mode = mix->meter_mode;
	const int preset_index = mix->preset_cursor;
	const bool stream_auto = mix->stream_auto;
	const unsigned stream_tracks =
		master_mix_stream_mask(mix->stream_manual_mask);
	struct master_mix_presets presets = mix->presets;
	pthread_mutex_unlock(&mix->ctrl_mutex);

	state_write_to_obs_data(data, &state);
	obs_data_set_int(data, "meter_mode", meter_mode);
	obs_data_set_bool(data, "stream_auto", stream_auto);
	obs_data_set_int(data, "stream_tracks", (long long)stream_tracks);
	obs_data_set_bool(data, "monitoring", mix->monitoring);
	obs_data_set_string(data, "output_device",
			    mix->output_device_id ? mix->output_device_id : "");
	obs_data_set_string(data, "record_dir",
			    mix->record_dir ? mix->record_dir : "");
	obs_data_set_int(data, "record_format", mix->record_format);

	/* Presets: name plus a state object each. */
	obs_data_array_t *preset_array = obs_data_array_create();
	for (size_t i = 0; i < presets.count; i++) {
		obs_data_t *item = obs_data_create();
		obs_data_set_string(item, "name", presets.items[i].name);
		state_write_to_obs_data(item, &presets.items[i].state);
		obs_data_array_push_back(preset_array, item);
		obs_data_release(item);
	}
	obs_data_set_array(data, "presets", preset_array);
	obs_data_array_release(preset_array);
	/* Which preset the controls were taken from or saved as, so the dock
	 * shows it in the combo again after a restart. */
	obs_data_set_int(data, "preset_index", preset_index);

	/* Extra per-track monitor outputs. */
	obs_data_array_t *send_array = obs_data_array_create();
	for (size_t i = 0; i < mix->monitor_output_count &&
			    i < MASTER_MIX_MAX_MONITOR_OUTPUTS;
	     i++) {
		obs_data_t *item = obs_data_create();
		obs_data_set_string(item, "device",
				    mix->monitor_outputs[i].device);
		obs_data_set_int(item, "track",
				 mix->monitor_outputs[i].track);
		obs_data_set_double(item, "gain",
				    (double)mix->monitor_outputs[i].gain);
		obs_data_array_push_back(send_array, item);
		obs_data_release(item);
	}
	obs_data_set_array(data, "monitor_outputs", send_array);
	obs_data_array_release(send_array);

	/* While trim mode is on, the journal follows the live entries (the
	 * user may have moved a source fader since the last write). Once the
	 * entries are gone - OBS releases the sources before the exit event -
	 * the last snapshot is kept: it is exactly what the next start needs,
	 * and rebuilding it from nothing would erase the repair data. */
	if (mix->trim_mode && master_mix_trim_count(&mix->trim) > 0)
		trim_journal_capture(mix);
	trim_journal_write(data, mix);

	if (obs_data_save_json_safe(data, file, "tmp", "bak")) {
		/* The journal on disk matches the live state again, so the
		 * periodic sync does not have to write another file. */
		mix->journal_dirty = false;
		status_clear_topic(STATUS_TOPIC_SAVE);
	} else {
		blog(LOG_WARNING,
		     "[Master Audio Mix] failed to save settings to '%s'",
		     file);
		report_status(MASTER_MIX_STATUS_ERROR, STATUS_TOPIC_SAVE,
			      MASTER_MIX_STATUS_MESSAGE_SAVE_FAILED, file, NULL,
			      0);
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
	const struct master_mix_state defaults = master_mix_state_default();
	state_write_to_obs_data(data, &defaults);
	obs_data_set_int(data, "meter_mode", 0);
	obs_data_set_bool(data, "stream_auto", true);
	obs_data_set_int(data, "stream_tracks",
			 (long long)MASTER_MIX_STREAM_MASK_ALL);
	obs_data_set_bool(data, "monitoring", false);
	obs_data_set_string(data, "output_device", "");
	obs_data_set_string(data, "record_dir", "");
	obs_data_set_int(data, "record_format", 0);
	obs_data_set_int(data, "preset_index", 0);

	obs_data_t *saved = obs_data_create_from_json_file_safe(file, "bak");
	if (saved) {
		obs_data_apply(data, saved);
		obs_data_release(saved);
	}
	bfree(file);

	struct master_mix_state state;
	state_read_from_obs_data(data, &state);
	const float gain = state.gain;
	const float monitor_gain = state.monitor_gain;
	const bool muted = state.muted;
	const bool limiter = state.limiter;
	const bool monitoring = obs_data_get_bool(data, "monitoring");
	const char *device = obs_data_get_string(data, "output_device");
	const char *record_dir = obs_data_get_string(data, "record_dir");
	int record_format = (int)obs_data_get_int(data, "record_format");
	if (record_format < 0)
		record_format = MASTER_MIX_RECORD_FORMAT_FLOAT32;
	if (record_format > 2)
		record_format = MASTER_MIX_RECORD_FORMAT_PCM16;
	int meter_mode = (int)obs_data_get_int(data, "meter_mode");
	if (meter_mode < 0)
		meter_mode = 0;
	if (meter_mode > 2)
		meter_mode = 2;
	const int saved_preset_index =
		(int)obs_data_get_int(data, "preset_index");
	const bool stream_auto = obs_data_get_bool(data, "stream_auto");
	const unsigned stream_tracks = master_mix_stream_mask(
		(unsigned)obs_data_get_int(data, "stream_tracks"));

	/* The first load of a session is the one that repairs what a session
	 * which ended while trimming left in the scene collection; every later
	 * load is a profile switch, which must not re-apply anything. */
	const bool first_load = g_journal_repair_pending;
	g_journal_repair_pending = false;

	/* A profile switch while the trim is live: the tracked base volumes
	 * belong to the profile being left, the journal below to the one being
	 * entered. Keeping the mode on would leave every source scaled under a
	 * journal that does not describe it (and with the master bus gain
	 * still bypassed), and the next save would write those foreign volumes
	 * into the new profile. Undo it before anything else touches the
	 * sources; the old profile keeps its journal on disk for a session
	 * that ended trimmed. */
	if (master_mix_trim_should_restore_on_profile_switch(first_load,
							     mix->trim_mode)) {
		const size_t live = master_mix_trim_count(&mix->trim);
		trim_restore_all(mix);
		blog(LOG_INFO,
		     "[Master Audio Mix] trim all sources: profile switch, "
		     "restored the faders of %d source(s)",
		     (int)live);
	}

	master_mix_set_monitoring(monitoring);

	/* Recorder settings of this profile. The active recording (if any) is
	 * not touched: it keeps writing to its file until stopped, and the new
	 * folder/format apply to the next start. */
	bfree(mix->record_dir);
	mix->record_dir =
		(record_dir && *record_dir) ? bstrdup(record_dir) : NULL;
	mix->record_format = record_format;

	/* Apply the saved controls under the lock in one step, so the audio
	 * thread never sees half of a profile (e.g. a new limiter threshold
	 * with the old ratio or track gains). */
	pthread_mutex_lock(&mix->ctrl_mutex);
	state_to_mix_locked(mix, &state, true);
	mix->meter_mode = meter_mode;
	mix->stream_auto = stream_auto;
	mix->stream_manual_mask = stream_tracks;
	stream_apply_routing_locked(mix);
	pthread_mutex_unlock(&mix->ctrl_mutex);
	mix->stream_routing_checked = 0;
	stream_refresh_from_obs(mix, true);

	/* Presets of this profile. Parsing OBS data can allocate and takes time,
	 * so it happens before ctrl_mutex is taken; the audio thread must not
	 * wait for profile parsing. */
	struct master_mix_preset loaded_presets[MASTER_MIX_MAX_PRESETS];
	size_t loaded_preset_count = 0;
	obs_data_array_t *preset_array =
		obs_data_get_array(data, "presets");
	if (preset_array) {
		const size_t n = obs_data_array_count(preset_array);
		for (size_t i = 0;
		     i < n && loaded_preset_count < MASTER_MIX_MAX_PRESETS;
		     i++) {
			obs_data_t *item = obs_data_array_item(preset_array, i);
			struct master_mix_preset *preset =
				&loaded_presets[loaded_preset_count];
			memset(preset, 0, sizeof(*preset));
			const char *name = obs_data_get_string(item, "name");
			snprintf(preset->name, sizeof(preset->name), "%s",
				 name ? name : "");
			state_read_from_obs_data(item, &preset->state);
			loaded_preset_count++;
			obs_data_release(item);
		}
		obs_data_array_release(preset_array);
	}
	pthread_mutex_lock(&mix->ctrl_mutex);
	master_mix_presets_init(&mix->presets);
	for (size_t i = 0; i < loaded_preset_count; i++)
		master_mix_presets_add(&mix->presets, loaded_presets[i].name,
				       &loaded_presets[i].state);
	/* The preset the profile was left on, so the dock shows it again; an
	 * index without a preset behind it falls back to the first one. */
	int preset_index = saved_preset_index;
	if (preset_index < 0 || preset_index >= (int)mix->presets.count)
		preset_index = 0;
	mix->preset_cursor = preset_index;
	mix->revision++;
	pthread_mutex_unlock(&mix->ctrl_mutex);

	/* Extra per-track monitor outputs of this profile. The configs are
	 * read here and the devices opened by send_slots_rebuild on this UI
	 * thread; outputs of the profile we left are destroyed here too. */
	struct master_mix_monitor_output
		loaded_sends[MASTER_MIX_MAX_MONITOR_OUTPUTS];
	size_t loaded_send_count = 0;
	obs_data_array_t *send_array =
		obs_data_get_array(data, "monitor_outputs");
	if (send_array) {
		const size_t n = obs_data_array_count(send_array);
		for (size_t i = 0; i < n &&
				    loaded_send_count <
					    MASTER_MIX_MAX_MONITOR_OUTPUTS;
		     i++) {
			obs_data_t *item = obs_data_array_item(send_array, i);
			struct master_mix_monitor_output *cfg =
				&loaded_sends[loaded_send_count];
			memset(cfg, 0, sizeof(*cfg));
			snprintf(cfg->device, sizeof(cfg->device), "%s",
				 obs_data_get_string(item, "device"));
			cfg->track = (int)obs_data_get_int(item, "track");
			if (cfg->track < 0)
				cfg->track = 0;
			if (cfg->track >= MASTER_MIX_MAX_TRACKS)
				cfg->track = MASTER_MIX_MAX_TRACKS - 1;
			cfg->gain = master_mix_track_gain_clamp(
				(float)obs_data_get_double(item, "gain"));
			loaded_send_count++;
			obs_data_release(item);
		}
		obs_data_array_release(send_array);
	}
	pthread_mutex_lock(&mix->ctrl_mutex);
	mix->monitor_output_count = loaded_send_count;
	if (loaded_send_count > 0)
		memcpy(mix->monitor_outputs, loaded_sends,
		       loaded_send_count * sizeof(loaded_sends[0]));
	pthread_mutex_unlock(&mix->ctrl_mutex);
	send_slots_rebuild(mix);

	/* A persisted device can be gone by the time the profile is loaded.
	 * Its selection is kept: the setter closes the output, keeps the id in
	 * the profile, says why nothing is playing and opens the device by
	 * itself once it is back (see master_mix_device_load_action and
	 * output_device_retry). */
	master_mix_set_output_device(device && *device ? device : "");

	/* Adopt the journal of the profile that was just loaded: the one in
	 * memory may belong to the profile we switched away from, and writing
	 * it back would leak one profile's volumes into another.
	 *
	 * On the first load of a session the journal is also *applied*: a
	 * session that ended while "Trim All Sources" was active left the
	 * scaled volumes in the scene collection (OBS writes it before the
	 * exit event), and this is what puts the user's own faders back. A
	 * later profile switch must not re-apply an old journal over volumes
	 * the user has changed since. */
	bool was_trimming = false;
	obs_data_t *trim = obs_data_get_obj(data, "trim");
	if (trim) {
		was_trimming = obs_data_get_bool(trim, "enabled");
		if (obs_data_get_bool(trim, "active"))
			trim_journal_load(mix, trim);
		else
			master_mix_journal_clear(&mix->journal);
		obs_data_release(trim);
	} else {
		/* No journal in this profile (pre-journal version, new
		 * profile, or trim was never used). */
		master_mix_journal_clear(&mix->journal);
	}
	/* Whatever the previous profile left dirty no longer applies. */
	mix->journal_dirty = false;

	bool journal_applied = false;
	if (first_load && mix->journal.active) {
		const size_t pending = mix->journal.count;
		trim_journal_repair(mix);
		/* Every journaled volume is back: nothing left to apply. */
		journal_applied = pending > 0 && mix->journal.count == 0;
	}

	/* Resume the mode the previous session died in - but only when the
	 * whole journal was applied. Re-entering the mode captures the current
	 * volumes as the new base volumes, so a source that is still scaled
	 * (missing from this scene collection, or not created yet) would turn
	 * its trimmed volume into the user's fader value and the kept entry
	 * could never repair it. With entries left over the mode stays off and
	 * the next start tries again. The rule itself lives in
	 * master_mix-trim.c so it is unit-tested. */
	if (master_mix_trim_should_resume(first_load, was_trimming,
					  journal_applied))
		master_mix_set_trim_mode(true);
	else if (journal_applied)
		/* Retire the applied journal on disk too: leaving it there would
		 * replay these volumes over whatever the user sets before the
		 * next clean exit. */
		master_mix_save_settings();

	blog(LOG_INFO,
	     "[Master Audio Mix] settings restored for profile '%s' "
	     "(gain %.2f, monitor %.2f, muted %s, limiter %s, monitoring %s, "
	     "device '%s')",
	     g_profile_path, (double)gain, (double)monitor_gain,
	     muted ? "yes" : "no", limiter ? "yes" : "no",
	     monitoring ? "yes" : "no", device ? device : "");

	obs_data_release(data);
}

void master_mix_free_settings(void)
{
	bfree(g_profile_path);
	g_profile_path = NULL;
}
