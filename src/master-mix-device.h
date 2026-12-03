/*
 * Master Audio Mix plugin for OBS Studio - output device selection policy
 *
 * A profile stores the id of the output device the master bus is played on, but
 * that id can be gone by the time the profile is loaded: Windows assigns a new
 * endpoint id when a device is re-plugged into another port, its driver is
 * reinstalled or a Bluetooth headset is paired again, and a PulseAudio sink
 * changes its name with the device. Opening such an id fails with "not found".
 *
 * This unit answers the two questions that decision needs - what to do with a
 * loaded selection, and when to look for a waiting device again - without any
 * OBS dependency, so both are unit-tested standalone
 * (tests/test_master_mix_device.c). The caller does the enumeration; the plugin
 * keeps the id and opens it as soon as the device shows up again.
 *
 * Copyright (C) 2026 Steffen Brumm
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

/** What loading a persisted output-device selection has to do. */
enum master_mix_device_load {
	/** Nothing is selected: the direct output stays off. */
	MASTER_MIX_DEVICE_LOAD_NONE = 0,
	/** Open the device now (the normal case). */
	MASTER_MIX_DEVICE_LOAD_OPEN,
	/** Keep the id and open it once the device is connected again. */
	MASTER_MIX_DEVICE_LOAD_WAIT,
};

/**
 * Decides what a device selection means.
 *
 * @param device_id   the persisted id (NULL or "" for "no device");
 * @param list_known  the enumeration produced at least one device, i.e. an id
 *                    that is missing from it is really missing;
 * @param found       the id was part of that enumeration.
 *
 * "default" is not an endpoint id (it is resolved against the audio server when
 * it is opened) and therefore always opens. An id that is absent from a usable
 * list is not gone for good: it waits, so the selection survives an unplugged
 * device. Without a usable list nothing can be concluded - the audio server may
 * not be up yet - so the id is opened (and either works or reports the failure)
 * instead of waiting for a list that may never come.
 */
enum master_mix_device_load
master_mix_device_load_action(const char *device_id, bool list_known,
			      bool found);

/**
 * How long a waiting selection waits between two looks at the device list.
 *
 * Enumerating endpoints is not free, and a device that is not there yet will not
 * appear within a few milliseconds either; once a second is fast enough to make
 * re-connecting feel immediate.
 */
#define MASTER_MIX_DEVICE_RETRY_INTERVAL_NS 1000000000ULL

/**
 * Whether a waiting selection may look for its device again. @p last_check_ns
 * is the time of the previous look (0 = never, which is due immediately). A
 * clock that moved backwards counts as due instead of blocking the check until
 * it catches up.
 */
bool master_mix_device_retry_due(uint64_t now_ns, uint64_t last_check_ns);
