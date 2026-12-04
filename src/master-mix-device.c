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
