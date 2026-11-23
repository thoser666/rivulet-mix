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

#include "master-mix.h"

/*
 * This source type exists so the master bus can flow through OBS' own
 * audio pipeline. The plugin creates exactly one instance internally as a
 * private source (see master_mix_init) and pushes the mastered mix into it
 * with obs_source_output_audio. Private keeps it out of scene collections
 * (a persistent global source would otherwise trip OBS' source-leak
 * detection and abort startup) and out of the Sources list; users control
 * it from the "Master Audio Mix" dock only.
 *
 * The audio of this source is deliberately not routed to any output track
 * (mixers = 0): the bus is the sum of the track mixes, so routing it back
 * into a track would create a feedback loop. Monitoring stays available.
 */

static const char *master_audio_source_get_name(void *type_data)
{
	UNUSED_PARAMETER(type_data);
	return obs_module_text("MasterAudioMix.SourceName");
}

static void *master_audio_source_create(obs_data_t *settings,
					obs_source_t *source)
{
	UNUSED_PARAMETER(settings);

	/* The plugin already owns the single bus instance. Reject any
	 * attempt to create a second one from the UI. */
	if (master_mix_has_source()) {
		blog(LOG_WARNING,
		     "[Master Audio Mix] refusing to create a second "
		     "Master Audio Mix source");
		return NULL;
	}

	struct master_mix_source {
		obs_source_t *source;
	} *data = bzalloc(sizeof(*data));
	data->source = source;
	return data;
}

static void master_audio_source_destroy(void *data)
{
	bfree(data);
}

struct obs_source_info master_audio_mix_source_info = {
	.id = "master_audio_mix_source",
	.type = OBS_SOURCE_TYPE_INPUT,
	.output_flags = OBS_SOURCE_AUDIO | OBS_SOURCE_ASYNC |
			OBS_SOURCE_DO_NOT_DUPLICATE,
	.get_name = master_audio_source_get_name,
	.create = master_audio_source_create,
	.destroy = master_audio_source_destroy,
};
