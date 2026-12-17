/*
 * Master Audio Mix plugin for OBS Studio - output device selection policy
 *
 * See master-mix-device.h for what this decides and why.
 *
 * Copyright (C) 2026 Steffen Brumm
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#include "master-mix-device.h"

#include <string.h>

enum master_mix_device_load
master_mix_device_load_action(const char *device_id, bool list_known,
			      bool found)
{
	/* Nothing selected: the direct output stays off. */
	if (!device_id || !*device_id)
		return MASTER_MIX_DEVICE_LOAD_NONE;

	/* "default" is a placeholder, not an endpoint: the backend resolves it
	 * against the audio server when it opens the device, so it can never be
	 * found in the device list - and must never wait for itself. */
	if (strcmp(device_id, "default") == 0)
		return MASTER_MIX_DEVICE_LOAD_OPEN;

	if (found)
		return MASTER_MIX_DEVICE_LOAD_OPEN;

	/* A missing id only proves the device is gone when the enumeration
	 * actually produced a list. An empty one proves nothing (PulseAudio may
	 * not be up yet, a Windows session may have no endpoint at all yet), and
	 * waiting there could keep a working selection silent forever. */
	return list_known ? MASTER_MIX_DEVICE_LOAD_WAIT
			  : MASTER_MIX_DEVICE_LOAD_OPEN;
}

bool master_mix_device_retry_due(uint64_t now_ns, uint64_t last_check_ns,
				 uint64_t interval_ns)
{
	/* 0 means "never checked": the first look may run right away. */
	if (last_check_ns == 0)
		return true;

	/* now < last is a clock that went backwards. Treat it as due instead of
	 * blocking the check until the clock catches up. */
	if (now_ns < last_check_ns)
		return true;

	return now_ns - last_check_ns >= interval_ns;
}

uint64_t master_mix_device_open_retry_delay_ns(unsigned attempt)
{
	/* Seconds between the attempts; the last value is the cap. Opening a
	 * busy device fails quickly, so a short first delay costs little and
	 * makes a device that was just released come back immediately. */
	static const uint64_t steps[] = {1, 2, 5, 10, 20, 30};
	const unsigned count = (unsigned)(sizeof(steps) / sizeof(steps[0]));

	if (attempt >= count)
		return MASTER_MIX_DEVICE_OPEN_RETRY_MAX_NS;

	return steps[attempt] * 1000000000ULL;
}

/* "default" is a keyword, not an id: OBS writes it in lower case, and a profile
 * edited by hand may not. Only the keyword is compared without case; concrete
 * ids are compared as the operating system writes them. */
static bool is_default_id(const char *id)
{
	static const char keyword[] = "default";

	if (!id)
		return false;

	for (size_t i = 0; i < sizeof(keyword); i++) {
		char c = id[i];
		if (c >= 'A' && c <= 'Z')
			c = (char)(c - 'A' + 'a');
		if (c != keyword[i])
			return false;
		if (c == '\0')
			return true;
	}

	return false;
}

bool master_mix_device_is_default(const char *id)
{
	return is_default_id(id);
}

bool master_mix_device_same(const char *a, const char *b, const char *default_id)
{
	/* An empty side is "no device" (monitoring off, direct output off). */
	if (!a || !*a || !b || !*b)
		return false;

	const bool a_default = is_default_id(a);
	const bool b_default = is_default_id(b);

	/* The state a fresh profile starts in: both sides follow the system. */
	if (a_default && b_default)
		return true;

	/* One side names a device, the other follows the system default: they are
	 * the same output only when the named device is that default. Without a
	 * resolved default the answer is unknown, and unknown is not a match. */
	if (a_default || b_default)
		return default_id && *default_id &&
		       strcmp(a_default ? b : a, default_id) == 0;

	return strcmp(a, b) == 0;
}

unsigned master_mix_device_loop_paths(const char *source_device,
				      const char *monitor_id,
				      const char *output_id,
				      const char *default_id)
{
	unsigned paths = MASTER_MIX_LOOP_PATH_NONE;

	/* A source without a device captures nothing, so it closes no loop. */
	if (!source_device || !*source_device)
		return paths;

	if (master_mix_device_same(source_device, monitor_id, default_id))
		paths |= MASTER_MIX_LOOP_PATH_MONITORING;
	if (master_mix_device_same(source_device, output_id, default_id))
		paths |= MASTER_MIX_LOOP_PATH_OUTPUT;
	return paths;
}

bool master_mix_device_loop_should_log(bool active, bool *logged)
{
	if (!logged)
		return false;
	if (!active) {
		*logged = false;
		return false;
	}
	if (*logged)
		return false;
	*logged = true;
	return true;
}

unsigned master_mix_device_loop_actions(unsigned paths)
{
	/* The buttons act on the monitoring path only. A loop through the
	 * direct output is fixed with the Output Device combo right above the
	 * warning, so it gets no monitoring action. */
	if (!(paths & MASTER_MIX_LOOP_PATH_MONITORING))
		return MASTER_MIX_LOOP_ACTION_NONE;

	return MASTER_MIX_LOOP_ACTION_DISABLE_MONITORING |
	       MASTER_MIX_LOOP_ACTION_CHANGE_MONITORING_DEVICE;
}
