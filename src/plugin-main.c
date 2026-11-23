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

#include "master-mix.h"

#ifndef MASTER_MIX_VERSION
#define MASTER_MIX_VERSION "1.0.0"
#endif

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("master-audio-mix", "en-US")

extern struct obs_source_info master_audio_mix_source_info;

/* Implemented in master-mix-dock.cpp (extern "C"). */
extern void master_mix_create_dock(void);
extern void master_mix_destroy_dock(void);
extern void master_mix_dock_refresh(void);

static void frontend_event(enum obs_frontend_event event, void *private_data)
{
	UNUSED_PARAMETER(private_data);

	switch (event) {
	case OBS_FRONTEND_EVENT_FINISHED_LOADING:
		/* Restore per-profile state before the dock reads it. */
		master_mix_load_settings();
		master_mix_create_dock();
		break;
	case OBS_FRONTEND_EVENT_PROFILE_CHANGED:
		/* Flush the previous profile, then restore the new one and
		 * update the dock controls. */
		master_mix_save_settings();
		master_mix_load_settings();
		master_mix_dock_refresh();
		break;
	case OBS_FRONTEND_EVENT_EXIT:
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

	blog(LOG_INFO, "[Master Audio Mix] loaded successfully");
	return true;
}

void obs_module_unload(void)
{
	obs_frontend_remove_event_callback(frontend_event, NULL);
	master_mix_destroy_dock();
	master_mix_shutdown();
	master_mix_free_settings();
	blog(LOG_INFO, "[Master Audio Mix] unloaded");
}
