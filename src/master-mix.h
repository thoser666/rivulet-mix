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

#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "master-mix-device.h"
#include "master-mix-eq.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MASTER_MIX_MAX_TRACKS 6

/** Maximum number of extra per-track monitor outputs (own device, own level). */
#define MASTER_MIX_MAX_MONITOR_OUTPUTS 4

/** Size of master_mix_monitor_output::device, including the terminating NUL. */
#define MASTER_MIX_MONITOR_DEVICE_MAX 256

/** Level snapshot shared between the audio thread (writer) and the
 *  UI thread (reader). */
struct master_mix_levels {
	/** True once the audio callback delivered its first block. */
	bool active;

	/** Post-fader master peak (after master gain/mute, clamped), 0..1. */
	float peak;

	/** Slowly decaying peak hold of the post-fader peak. */
	float peak_hold;

	/** Pre-fader master peak (the real mixed signal, unclamped, before
	 *  gain and effects). Kept for reference; the clipping indicator uses
	 *  the bus output after compressor and limiter. */
	float pre_peak;

	/** True when the bus output after compressor and limiter (before the
	 *  safety clamp) exceeded 0 dBFS in the last block. False while the
	 *  limiter or compressor hold a hot mix below full scale. */
	bool clipping;

	/** Gain reduction the master limiter applied in the last block, in dB
	 *  (>= 0; 0 when it did not act or is switched off). */
	float limiter_reduction;

	/** Gain reduction the master compressor applied in the last block, dB. */
	float compressor_reduction;

	/** RMS of the post-fader bus in the last block (linear, 0..1). */
	float rms;

	/** Inter-sample (4x) true-peak estimate of the post-fader bus. */
	float true_peak;

	/** Momentary (~400 ms) and short-term (~3 s) loudness in LUFS.
	 *  -120 means silence / not measured yet. */
	float momentary_lufs;
	float short_lufs;

	/** Peak level of each of the 6 output track mixes (post track
	 *  fader/mute, so a muted track reads zero). */
	float track_peaks[MASTER_MIX_MAX_TRACKS];

	/** Measurement-only stream (encoder) mix: the sum of the track mixes
	 *  selected for OBS' stream output, captured before the plugin's
	 *  track faders, ducking, master gain and effects. Unclamped, so a
	 *  hot encoder mix stays visible. -120 LUFS means silence. */
	float stream_peak;
	float stream_true_peak;
	float stream_momentary_lufs;
	float stream_short_lufs;
	bool stream_clipping;
	/** Track masks currently measured and the record mask read from OBS. */
	unsigned stream_mask;
	unsigned stream_record_mask;
	bool stream_from_obs;
	/** True when the stream and record selections are both known and differ. */
	bool stream_record_differs;
};

/** One configured per-track monitor output (extra device, own level). */
struct master_mix_monitor_output {
	char device[MASTER_MIX_MONITOR_DEVICE_MAX];
	/** Output track 0..5 whose post-fader audio is played. */
	int track;
	/** Linear level 0..1.5. */
	float gain;
};

/** Severity of a message the core reports to the dock. */
enum master_mix_status_kind {
	MASTER_MIX_STATUS_INFO = 0,
	MASTER_MIX_STATUS_WARNING,
	MASTER_MIX_STATUS_ERROR,
};

/**
 * Which message is being reported.
 *
 * The core reports the message, not the sentence: wording is UI, and the
 * status line has to follow the dock's language like every other label. The
 * dock turns this id plus the arguments in master_mix_status into text via
 * the module's locale (data/locale), so a new message needs an entry there
 * and nothing else.
 */
enum master_mix_status_message {
	MASTER_MIX_STATUS_MESSAGE_NONE = 0,
	/** Trim journal applied only in part: source missing or retired. */
	MASTER_MIX_STATUS_MESSAGE_TRIM_JOURNAL_PARTIAL,
	/** Trim journal applied completely - faders were moved on startup. */
	MASTER_MIX_STATUS_MESSAGE_TRIM_JOURNAL_RESTORED,
	/** Trim mode enabled, but no source is routed to an output track. */
	MASTER_MIX_STATUS_MESSAGE_TRIM_NO_SOURCES,
	/** The selected output device could not be opened (busy, or a format
	 *  the backend refuses). The selection is kept and the open is repeated
	 *  with a growing delay, so the message stays until it succeeds. */
	MASTER_MIX_STATUS_MESSAGE_DEVICE_FAILED,
	/** The persisted output device is not connected (unplugged, or a new
	 *  endpoint id after a re-plug or driver reinstall). The selection is
	 *  kept, the dock lists it as not connected, and the output opens by
	 *  itself once the device is back. */
	MASTER_MIX_STATUS_MESSAGE_DEVICE_MISSING,
	/** The output device stopped working while it was in use (unplugged,
	 *  disabled, or the audio service restarted). The selection is kept and
	 *  the device is opened again by itself once it is back. */
	MASTER_MIX_STATUS_MESSAGE_DEVICE_LOST,
	/** The profile settings file could not be written. */
	MASTER_MIX_STATUS_MESSAGE_SAVE_FAILED,
	/** Bus recorder is running; detail = active WAV file path. */
	MASTER_MIX_STATUS_MESSAGE_RECORDER_ACTIVE,
	/** Recording could not start because the target folder is missing;
	 *  detail = configured folder. */
	MASTER_MIX_STATUS_MESSAGE_RECORDER_FOLDER_MISSING,
	/** Recording could not start because the file could not be created;
	 *  detail = attempted file path. */
	MASTER_MIX_STATUS_MESSAGE_RECORDER_OPEN_FAILED,
	/** Recording stopped because writing failed (disk full, removed drive);
	 *  detail = active file path. The audio path keeps running. */
	MASTER_MIX_STATUS_MESSAGE_RECORDER_WRITE_FAILED,
	/** Recording stopped cleanly because the WAV RIFF size limit (4 GB)
	 *  was reached; detail = active file path. The audio path keeps
	 *  running and a new recording can be started. */
	MASTER_MIX_STATUS_MESSAGE_RECORDER_SIZE_LIMIT,
};

/** Bus recorder output formats; values match master_mix_wav_format and are
 *  persisted as "record_format". */
enum master_mix_record_format {
	MASTER_MIX_RECORD_FORMAT_FLOAT32 = 0,
	MASTER_MIX_RECORD_FORMAT_PCM24 = 1,
	MASTER_MIX_RECORD_FORMAT_PCM16 = 2,
};

/** Size of master_mix_status::detail, including the terminating NUL. */
#define MASTER_MIX_STATUS_TEXT_MAX 256

/** Number of int arguments a status message can carry. */
#define MASTER_MIX_STATUS_VALUES_MAX 4

/**
 * One current message for the dock's status line.
 *
 * The core keeps a single message: errors are otherwise only written to the
 * OBS log, which a user watching the dock never opens. The dock polls this
 * snapshot with the other telemetry, formats it in the active UI language and
 * shows it until the user dismisses it or a newer message replaces it.
 *
 * The arguments are message-specific; the dock documents what each message
 * puts where (see statusMessageText() in master-mix-dock.cpp). Keeping them
 * out of a formatted string is what keeps the wording translatable.
 */
struct master_mix_status {
	enum master_mix_status_kind kind;
	enum master_mix_status_message message;
	/** Message-specific text argument (device id, settings path). */
	char detail[MASTER_MIX_STATUS_TEXT_MAX];
	/** Message-specific numbers, unused slots are 0. */
	int values[MASTER_MIX_STATUS_VALUES_MAX];
};

/** Size of master_mix_monitor_loop::source, including the terminating NUL. */
#define MASTER_MIX_LOOP_SOURCE_MAX 128

/** Size of master_mix_monitor_loop::device, including the terminating NUL. */
#define MASTER_MIX_LOOP_DEVICE_MAX 256

/**
 * The current monitoring loop, found by the plugin's own timer on the UI
 * thread (independent of the dock): a Desktop Audio source records the device
 * the master bus plays on, through OBS monitoring or through the direct output
 * device (or both).
 */
struct master_mix_monitor_loop {
	/** True while a source closes the loop. */
	bool active;
	/** Which playback path closes it (master_mix_loop_path flags). */
	unsigned paths;
	/** Name of the Desktop Audio source that captures the device. */
	char source[MASTER_MIX_LOOP_SOURCE_MAX];
	/** Name (or id) of the device that is captured and played on. */
	char device[MASTER_MIX_LOOP_DEVICE_MAX];
};

/**
 * Runs the monitoring loop check right away (UI thread). The module's own timer
 * also calls it once a second, so the loop is noticed and reaches the OBS log
 * even when the dock is closed. The log gets one warning line per appearance.
 */
void master_mix_refresh_monitor_loop(void);

/**
 * Copies the last monitoring loop check into @p out and returns whether a loop
 * is active. Call from the UI thread. A closed dock reads this to show the
 * warning; the check itself does not depend on the dock.
 */
bool master_mix_get_monitor_loop(struct master_mix_monitor_loop *out);

/** Initialises the master bus. Must be called after the plugin's source
 *  type has been registered. Returns false on failure. */
bool master_mix_init(void);

/** Tears down the master bus. */
void master_mix_shutdown(void);

/** Controls (call from the UI thread). */

/** Linear master gain, 0.0 .. 1.5 (150 %). Default 1.0. */
void master_mix_set_gain(float gain);
float master_mix_get_gain(void);

void master_mix_set_muted(bool muted);
bool master_mix_get_muted(void);

/** Master limiter: keeps the post-fader bus at its threshold (default -1 dBFS,
 *  adjustable -20..0 dBFS) with an instantaneous attack and an adjustable
 *  release (default 100 ms, 10..1000 ms) instead of letting it hard-clip. It
 *  acts on what the plugin outputs (monitoring and the direct device output)
 *  and on the master meter; it cannot change the stream/record level, which
 *  OBS mixes itself (see "Trim All Sources"). Off by default. */
void master_mix_set_limiter(bool enabled);
bool master_mix_get_limiter(void);

/** Per-track fader, 0.0 .. 1.5 (150 %). Applies to the plugin's master bus
 *  and the per-track monitor outputs only; OBS' own stream/record mix is
 *  unaffected. Default 1.0. */
void master_mix_set_track_gain(int track, float gain);
float master_mix_get_track_gain(int track);

/** Mutes one track in the plugin's master bus (the track meter reads zero). */
void master_mix_set_track_muted(int track, bool muted);
bool master_mix_get_track_muted(int track);

/** Master limiter parameters: threshold in dBFS (-20..0, default -1) and
 *  release in ms (10..1000, default 100). */
void master_mix_set_limiter_params(float threshold_db, float release_ms);
void master_mix_get_limiter_params(float *threshold_db, float *release_ms);

/** Optional master-bus compressor, before the limiter. */
void master_mix_set_compressor(bool enabled);
bool master_mix_get_compressor(void);
void master_mix_set_compressor_params(float threshold_db, float ratio,
				      float attack_ms, float release_ms);
void master_mix_get_compressor_params(float *threshold_db, float *ratio,
				      float *attack_ms,
				      float *release_ms);

/** Optional parametric master-bus EQ, before the compressor and the limiter:
 *  five fixed bands (low shelf, three bells, high shelf), stereo-linked.
 *  Per band: bypass, frequency 20..20000 Hz, gain -12..+12 dB and Q (bells
 *  0.1..10, shelf slope 0.1..1.0). Off and flat by default; a disabled or
 *  flat EQ changes no sample. Acts on the plugin's output and master meter,
 *  not on OBS' stream/record mix. */
void master_mix_set_eq(bool enabled);
bool master_mix_get_eq(void);
void master_mix_set_eq_band(int band, bool enabled, float frequency_hz,
			    float gain_db, float q);
void master_mix_get_eq_band(int band, bool *enabled, float *frequency_hz,
			    float *gain_db, float *q);

/** Stream mix guard (measurement only): sums the OBS output tracks that feed
 *  the stream encoder and measures peak, true peak and short-term loudness
 *  with a second preallocated meter. It never changes the audio path, the
 *  plugin bus, OBS' stream/record mix or presets.
 *
 *  With auto reading on (default), the stream and record track masks come
 *  from OBS' profile config and follow a changed routing without a restart;
 *  if they cannot be read, all six tracks are measured. Setting the tracks
 *  manually turns auto reading off; the manual mask is saved per profile. */
void master_mix_set_stream_auto(bool auto_read);
bool master_mix_get_stream_auto(void);
/** Selects the tracks to measure manually (bit 0 = track 1, 0 measures
 *  silence) and turns auto reading off. */
void master_mix_set_stream_tracks(unsigned mask);
/** Effective tracks measured right now (resolved for the current mode). */
unsigned master_mix_get_stream_tracks(void);
/** Tracks OBS records, or the effective stream mask when unknown. */
unsigned master_mix_get_record_tracks(void);
/** True when the last auto read got the routing from OBS. */
bool master_mix_stream_from_obs(void);
/** True when the stream and record selections are known and differ. */
bool master_mix_stream_record_differs(void);

/** Auto-ducking: lowers @p target_track while @p trigger_track is above
 *  -30 dBFS, in the plugin bus only. Tracks are 0..5; amount 0..30 dB. */
void master_mix_set_ducking(bool enabled);
bool master_mix_get_ducking(void);
void master_mix_set_ducking_params(int trigger_track, int target_track,
				   float amount_db);
void master_mix_get_ducking_params(int *trigger_track, int *target_track,
				   float *amount_db);

/** Meter readout mode: 0 = peak, 1 = RMS, 2 = short-term LUFS. */
void master_mix_set_meter_mode(int mode);
int master_mix_get_meter_mode(void);

/** Extra per-track monitor outputs: up to MASTER_MIX_MAX_MONITOR_OUTPUTS
 *  devices, each playing one track at its own level. */
size_t master_mix_get_monitor_outputs(struct master_mix_monitor_output *out,
				      size_t max);
bool master_mix_add_monitor_output(const char *device_id, int track,
				   float gain);
bool master_mix_update_monitor_output(size_t index, const char *device_id,
				      int track, float gain);
bool master_mix_remove_monitor_output(size_t index);

/** Mixer presets: save the current mixer control state (master and monitor
 *  gain, mute, limiter, compressor, equalizer, ducking, track faders/mute)
 *  under a name,
 *  apply it again, or step through the saved presets (hotkeys). Presets do
 *  not store monitor outputs, meter mode, monitoring or the output device. */
size_t master_mix_get_preset_count(void);
const char *master_mix_get_preset_name(size_t index);
/** Index of the preset that was applied or saved last (0 when none). Saved
 *  with the profile and restored on load, so the dock can show it again. */
int master_mix_get_preset_index(void);
bool master_mix_save_preset(const char *name);
bool master_mix_delete_preset(size_t index);
bool master_mix_apply_preset(size_t index);

/** Monotonic counter bumped by every control change, so the dock can catch
 *  up after a hotkey or preset without polling every widget. */
unsigned master_mix_get_revision(void);

/** Hotkey actions (thread-safe, called from OBS' hotkey callbacks): toggle
 *  master mute, and apply the next/previous preset (@p direction +1/-1). */
void master_mix_hotkey_toggle_mute(void);
void master_mix_hotkey_step_preset(int direction);

/** Monitor volume, 0.0 .. 1.0 (100 %). Scales only the two playback paths -
 *  the direct device output and OBS audio monitoring - and sits behind the
 *  limiter and behind the master meter: what the meter shows, what the
 *  clipping indicator flags and what OBS mixes into the stream/record stay
 *  untouched. It exists for "Trim All Sources", where the master fader sets
 *  the level that goes into the stream and can no longer double as a
 *  headphone volume. Default 1.0. */
void master_mix_set_monitor_gain(float gain);
float master_mix_get_monitor_gain(void);

/** Routes the master bus through OBS audio monitoring
 *  (OBS Settings > Audio > Monitoring Device). */
void master_mix_set_monitoring(bool enabled);
bool master_mix_get_monitoring(void);

/** Resets the held peak level. */
void master_mix_reset_peak_hold(void);

/** Selects the audio device the master bus is played back on.
 *  Pass NULL or "" to disable direct device output (the bus then only
 *  reaches OBS' own audio monitoring / the "Master Audio Mix" source).
 *  "default" selects the system default render endpoint; otherwise pass
 *  an id from obs_enum_audio_monitoring_devices. An id that is not part of
 *  that list any more (the device was unplugged, or it got a new endpoint id)
 *  stays selected: nothing is opened until the device is back, and
 *  master_mix_output_device_pending() reports that state. A device that is in
 *  the list but cannot be opened (another application holds it in exclusive
 *  mode) also stays selected, and the open is repeated by itself with a
 *  growing delay instead of waiting for the user to pick it again. */
void master_mix_set_output_device(const char *device_id);
const char *master_mix_get_output_device(void);

/** True while the selected device is not connected: its id is kept (persisted
 *  and shown in the dock) and the output is opened as soon as the device
 *  appears again. */
bool master_mix_output_device_pending(void);

/** One step of the device housekeeping: retry a selection that waits for its
 *  device or whose open failed, and notice a device that stopped working while
 *  it was in use (including the per-track monitor outputs). Called from the module's own timer on the UI thread - not
 *  from the dock's meter refresh, which only runs while the dock exists and
 *  therefore used to keep a closed dock from retrying anything. Must not be
 *  called before master_mix_init() (no-op after master_mix_shutdown()). */
void master_mix_device_tick(void);

/** "Trim All Sources" mode: the master fader additionally scales the
 *  volume of every source that is routed to an output track
 *  (actual = base * gain), so the fader affects the real stream/record
 *  mix. Base volumes are tracked via each source's "volume" signal and
 *  restored when the mode is disabled. While active, the master bus gain
 *  is fixed at 1.0 so the meter reports the real (trimmed) mix.
 *
 *  OBS saves the scene collection with the scaled volumes, so the base
 *  volumes are also journaled in the profile and put back on the next
 *  start (see master_mix_load_settings). The mode itself is persisted as
 *  well: it is resumed when the whole journal could be applied, i.e. when
 *  the previous session ended without restoring the faders, and it stays
 *  off after a regular exit. Entries whose source is missing are kept for a
 *  later start. */
void master_mix_set_trim_mode(bool enabled);
bool master_mix_get_trim_mode(void);

/** Best-effort in-memory restore of the trimmed source volumes (called on
 *  exit and on module unload; a no-op once OBS has released the sources).
 *  It cannot change what was already saved - the scene volumes are repaired
 *  from the persisted journal on the next start, which is why the journal is
 *  written up to the last moment and only retired once it was applied.
 *  No-op when the mode is off. */
void master_mix_restore_trim_volumes(void);

/** Prepares the trim for a scene-collection switch. Call from the
 *  ..._SCENE_COLLECTION_CHANGING handler: OBS writes the outgoing collection
 *  right after that event, so putting the pre-trim volumes back here is what
 *  keeps them in that file.
 *
 *  This is a profile switch for the trim only: the sources the mode tracks are
 *  about to be destroyed, so the mode ends (matching the profile-switch
 *  policy) and the journal starts over with the new collection's sources. The
 *  master fader, mute, monitoring and the output device are untouched - they
 *  belong to the profile, which does not change. No-op when the mode is off. */
void master_mix_prepare_scene_collection_switch(void);

/** Returns true while the plugin-owned bus source exists. Used to reject
 *  user attempts to create additional instances of the source. */
bool master_mix_has_source(void);

/** Bus recorder (WAV) - UI thread API.
 *
 * The goal is a WAV of the processed master bus (after gain, compressor,
 * limiter and safety clamp, before monitor volume): the same signal the
 * master meter shows. The audio thread only copies the planar float bus into
 * the recorder's ring buffer; the writer thread converts and writes the file.
 * OBS' stream/record mix and the output tracks are never touched.
 *
 * The settings (target folder and format) are persisted per profile; the
 * recording itself is not. Leaving the folder empty selects nothing until the
 * user picks one (the dock pre-fills the Movies folder). */

/** Sets the target folder for new recordings (NULL/"" clears it). Takes
 *  effect with the next master_mix_record_start(). */
void master_mix_set_record_dir(const char *path);
const char *master_mix_get_record_dir(void);

/** Selects the WAV sample format (enum master_mix_record_format); out-of-range
 *  values are clamped. Takes effect with the next start. */
void master_mix_set_record_format(int format);
int master_mix_get_record_format(void);

/** True while a recording is running. */
bool master_mix_is_recording(void);

/** The active recording file; empty string when no recording is running. */
const char *master_mix_get_record_path(void);

/**
 * Starts recording the master bus into a new WAV file in the configured
 * folder. Returns false and reports a status error when the folder is missing
 * or the file cannot be created; the audio path is unaffected. On success the
 * status line shows the active file.
 */
bool master_mix_record_start(void);

/**
 * Stops the active recording: detaches it from the audio thread, drains the
 * ring, writes the final WAV header and closes the file. Called by the dock,
 * on shutdown and by the device timer when the writer hit a write error.
 */
void master_mix_record_stop(void);

/** Telemetry (call from the UI thread). */
void master_mix_get_levels(struct master_mix_levels *out);

/** Drops the current message (the dock's dismiss button). */
void master_mix_clear_status(void);

/**
 * Copies the current status snapshot into @p out. Returns false when there is
 * no message (then @p out is zeroed). Call from the UI thread.
 */
bool master_mix_get_status(struct master_mix_status *out);

/**
 * Persists the master fader (gain), monitor volume, mute, limiter (with its
 * parameters), compressor, equalizer (enabled and the five bands), ducking,
 * track faders/mute, meter mode, the stream mix selection, presets,
 * monitor outputs, monitoring, output device, recorder folder/format and the
 * "Trim All Sources" journal (the pre-trim volume of every trimmed source) to the current OBS
 * profile as a JSON file ("<profile-path>/master-audio-mix.json"). Call from
 * the UI thread.
 */
void master_mix_save_settings(void);

/**
 * Restores the controls saved by master_mix_save_settings() (gain, monitor
 * volume, mute, limiter, compressor, equalizer, ducking, track faders/mute,
 * meter mode,
 * stream mix selection, presets, monitor outputs, monitoring, output device and recorder folder/format) from the current
 * OBS profile. Missing values keep their defaults (gain 1.0, monitor volume
 * 1.0, unmuted, limiter off, monitoring off, no device). On the first call of a session it also
 * repairs source volumes that a previous session left trimmed and resumes
 * trim mode when the whole journal was applied. A later call is a profile
 * switch: a trim that is still live is undone first, so one profile's base
 * volumes never end up in another profile's journal. Call from the UI thread;
 * the bus must be initialised.
 *
 * The repair matches journal entries by the source UUID (journal format v2),
 * falling back to the source name only for entries written by format v1, so a
 * renamed source is repaired instead of being counted as missing.
 */
void master_mix_load_settings(void);

/** Releases the cached profile path (call once on module unload). */
void master_mix_free_settings(void);

#ifdef __cplusplus
}
#endif
