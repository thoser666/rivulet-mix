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
 * Fallback backend: the master bus still flows through OBS' own audio
 * monitoring (the plugin's OBS source + Monitor button), but direct
 * device output is unavailable on this platform.
 */

#include "master-mix-output.h"

struct master_mix_output {
	char *device_id;
};

struct master_mix_output *master_mix_output_create(const char *device_id)
{
	struct master_mix_output *output =
		bzalloc(sizeof(struct master_mix_output));
	output->device_id = bstrdup(device_id ? device_id : "");
	return output;
}

void master_mix_output_destroy(struct master_mix_output *output)
{
	if (!output)
		return;
	bfree(output->device_id);
	bfree(output);
}

void master_mix_output_audio(struct master_mix_output *output,
			     struct obs_audio_data *audio)
{
	UNUSED_PARAMETER(output);
	UNUSED_PARAMETER(audio);
}

const char *master_mix_output_get_device_id(
	const struct master_mix_output *output)
{
	return output ? output->device_id : NULL;
}

bool master_mix_output_lost(const struct master_mix_output *output)
{
	/* There is no device behind this backend, so there is nothing to lose. */
	UNUSED_PARAMETER(output);
	return false;
}

char *master_mix_default_output_device_id(void)
{
	/* No audio server behind this backend, so there is no default endpoint to
	 * resolve; the caller keeps the conservative answer. */
	return NULL;
}
