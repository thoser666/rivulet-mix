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
#include <obs-hotkey.h>
#include <util/task.h>

#include "master-mix.h"
#include "master-mix-timer.h"

#ifndef MASTER_MIX_VERSION
/* Only a build that bypasses CMake gets here. A number would be a second
 * place to keep in sync with CMakeLists.txt - and a stale one is what the
 * log would report - so say that the version is unknown instead. */
#define MASTER_MIX_VERSION "unknown"
#endif

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("master-audio-mix", "en-US")

extern struct obs_source_info master_audio_mix_source_info;

/* Implemented in master-mix-dock.cpp (extern "C"). */
extern void master_mix_create_dock(void);
extern void master_mix_destroy_dock(void);
extern void master_mix_dock_refresh(void);
extern void master_mix_dock_refresh_dip(void);

/* Hotkeys (registered on the frontend so they work with the dock closed).
 * The core update is thread-safe; the save and the dock refresh run on the
 * UI thread through obs_queue_task. */
static obs_hotkey_id g_hotkey_toggle_mute = OBS_INVALID_HOTKEY_ID;
static obs_hotkey_id g_hotkey_cough = OBS_INVALID_HOTKEY_ID;
static obs_hotkey_id g_hotkey_privacy = OBS_INVALID_HOTKEY_ID;
static obs_hotkey_id g_hotkey_preset_next = OBS_INVALID_HOTKEY_ID;
static obs_hotkey_id g_hotkey_preset_previous = OBS_INVALID_HOTKEY_ID;

static void hotkey_ui_sync(void *data)
{
	UNUSED_PARAMETER(data);
	master_mix_save_settings();
	master_mix_dock_refresh();
}

static void hotkey_toggle_mute(void *data, obs_hotkey_id id, obs_hotkey_t *key,
			       bool pressed)
{
	UNUSED_PARAMETER(data);
	UNUSED_PARAMETER(id);
	UNUSED_PARAMETER(key);
	if (!pressed)
		return;
	master_mix_hotkey_toggle_mute();
	obs_queue_task(OBS_TASK_UI, hotkey_ui_sync, NULL, false);
}

static void hotkey_ui_refresh(void *data)
{
	UNUSED_PARAMETER(data);
	master_mix_dock_refresh();
}

static void hotkey_ui_refresh_dip(void *data)
{
	UNUSED_PARAMETER(data);
	master_mix_dock_refresh_dip();
}

/* Cough is a hold hotkey: OBS reports the press and the release. Only the
 * dip controls are refreshed, so holding the key does not rebuild the dock. */
static void hotkey_cough(void *data, obs_hotkey_id id, obs_hotkey_t *key,
			 bool pressed)
{
	UNUSED_PARAMETER(data);
	UNUSED_PARAMETER(id);
	UNUSED_PARAMETER(key);
	master_mix_set_cough_held(pressed);
	obs_queue_task(OBS_TASK_UI, hotkey_ui_refresh_dip, NULL, false);
}

static void hotkey_toggle_privacy(void *data, obs_hotkey_id id,
				  obs_hotkey_t *key, bool pressed)
{
	UNUSED_PARAMETER(data);
	UNUSED_PARAMETER(id);
	UNUSED_PARAMETER(key);
	if (!pressed)
		return;
	master_mix_hotkey_toggle_privacy();
	obs_queue_task(OBS_TASK_UI, hotkey_ui_refresh, NULL, false);
}

static void hotkey_preset_next(void *data, obs_hotkey_id id,
			       obs_hotkey_t *key, bool pressed)
{
	UNUSED_PARAMETER(data);
	UNUSED_PARAMETER(id);
	UNUSED_PARAMETER(key);
	if (!pressed)
		return;
	master_mix_hotkey_step_preset(1);
	obs_queue_task(OBS_TASK_UI, hotkey_ui_sync, NULL, false);
}

static void hotkey_preset_previous(void *data, obs_hotkey_id id,
				   obs_hotkey_t *key, bool pressed)
{
	UNUSED_PARAMETER(data);
	UNUSED_PARAMETER(id);
	UNUSED_PARAMETER(key);
	if (!pressed)
		return;
	master_mix_hotkey_step_preset(-1);
	obs_queue_task(OBS_TASK_UI, hotkey_ui_sync, NULL, false);
}

static void register_hotkeys(void)
{
	g_hotkey_toggle_mute = obs_hotkey_register_frontend(
		"master-audio-mix.toggle-mute",
		obs_module_text("MasterAudioMix.HotkeyToggleMute"),
		hotkey_toggle_mute, NULL);
	g_hotkey_cough = obs_hotkey_register_frontend(
		"master-audio-mix.cough",
		obs_module_text("MasterAudioMix.HotkeyCough"), hotkey_cough, NULL);
	g_hotkey_privacy = obs_hotkey_register_frontend(
		"master-audio-mix.toggle-privacy",
		obs_module_text("MasterAudioMix.HotkeyPrivacy"), hotkey_toggle_privacy,
		NULL);
	g_hotkey_preset_next = obs_hotkey_register_frontend(
		"master-audio-mix.preset-next",
		obs_module_text("MasterAudioMix.HotkeyPresetNext"),
		hotkey_preset_next, NULL);
	g_hotkey_preset_previous = obs_hotkey_register_frontend(
		"master-audio-mix.preset-previous",
		obs_module_text("MasterAudioMix.HotkeyPresetPrevious"),
		hotkey_preset_previous, NULL);
}

static void unregister_hotkeys(void)
{
	if (g_hotkey_toggle_mute != OBS_INVALID_HOTKEY_ID)
		obs_hotkey_unregister(g_hotkey_toggle_mute);
	if (g_hotkey_cough != OBS_INVALID_HOTKEY_ID)
		obs_hotkey_unregister(g_hotkey_cough);
	if (g_hotkey_privacy != OBS_INVALID_HOTKEY_ID)
		obs_hotkey_unregister(g_hotkey_privacy);
	if (g_hotkey_preset_next != OBS_INVALID_HOTKEY_ID)
		obs_hotkey_unregister(g_hotkey_preset_next);
	if (g_hotkey_preset_previous != OBS_INVALID_HOTKEY_ID)
		obs_hotkey_unregister(g_hotkey_preset_previous);
	g_hotkey_toggle_mute = OBS_INVALID_HOTKEY_ID;
	g_hotkey_cough = OBS_INVALID_HOTKEY_ID;
	g_hotkey_privacy = OBS_INVALID_HOTKEY_ID;
	g_hotkey_preset_next = OBS_INVALID_HOTKEY_ID;
	g_hotkey_preset_previous = OBS_INVALID_HOTKEY_ID;
}

static void frontend_event(enum obs_frontend_event event, void *private_data)
{
	UNUSED_PARAMETER(private_data);

	switch (event) {
	case OBS_FRONTEND_EVENT_FINISHED_LOADING:
		/* Restore per-profile state before the dock reads it. */
		master_mix_load_settings();
		master_mix_create_dock();
		break;
	case OBS_FRONTEND_EVENT_PROFILE_CHANGING:
		/* Fired while the *old* profile is still the current one, which
		 * is the only moment our state can be written to the profile it
		 * belongs to. Saving on ..._CHANGED instead would write the old
		 * values into the newly active profile's file, and the load right
		 * after it would read them straight back - per-profile settings
		 * would silently turn into global ones. */
		master_mix_save_settings();
		break;
	case OBS_FRONTEND_EVENT_PROFILE_CHANGED:
		/* The new profile is active now: restore its state and let the
		 * dock controls catch up. */
		master_mix_load_settings();
		master_mix_dock_refresh();
		break;
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGING:
		/* Fired while the outgoing collection is still loaded and before
		 * OBS writes it: the only moment the trimmed volumes can be put
		 * back into that file. See
		 * master_mix_prepare_scene_collection_switch(). */
		master_mix_prepare_scene_collection_switch();
		break;
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGED:
		/* The switch ended the trim mode (its sources are gone), so let
		 * the dock show that instead of a checked box for a mode that is
		 * no longer active. */
		master_mix_dock_refresh();
		break;
	case OBS_FRONTEND_EVENT_SCRIPTING_SHUTDOWN:
		/* Last point where the scene sources still exist - OBS
		 * releases them right after this event. Flush the trim journal
		 * now so it holds the exact pre-trim volumes; the repair on the
		 * next start reads it. */
		master_mix_save_settings();
		break;
	case OBS_FRONTEND_EVENT_EXIT:
		/* Best effort only: the scene collection was written *before*
		 * this event and the sources are gone, so what actually fixes
		 * the saved volumes is the journal repair on the next start. */
		master_mix_restore_trim_volumes();
		master_mix_save_settings();
		master_mix_destroy_dock();
		break;
	default:
		break;
	}
}

bool obs_module_load(void)
{
	blog(LOG_INFO, "[Master Audio Mix] loading version %s",
	     MASTER_MIX_VERSION);

	obs_register_source(&master_audio_mix_source_info);

	if (!master_mix_init()) {
		blog(LOG_ERROR,
		     "[Master Audio Mix] failed to initialise the master "
		     "bus; plugin disabled");
		return false;
	}

	obs_frontend_add_event_callback(frontend_event, NULL);
	/* The device output retries on its own timer, not on the dock's meter
	 * refresh: a closed dock must not leave a missing or busy device
	 * unopened for the whole session. */
	master_mix_start_device_timer();
	register_hotkeys();

	blog(LOG_INFO, "[Master Audio Mix] loaded successfully");
	return true;
}

void obs_module_unload(void)
{
	obs_frontend_remove_event_callback(frontend_event, NULL);
	unregister_hotkeys();
	/* Before the bus goes away: the tick uses it. */
	master_mix_stop_device_timer();
	master_mix_destroy_dock();
	master_mix_shutdown();
	master_mix_free_settings();
	blog(LOG_INFO, "[Master Audio Mix] unloaded");
}
