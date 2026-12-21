/*
 * Master Audio Mix plugin for OBS Studio - output device selection policy
 *
 * A profile stores the id of the output device the master bus is played on, but
 * that id can be gone by the time the profile is loaded: Windows assigns a new
 * endpoint id when a device is re-plugged into another port, its driver is
 * reinstalled or a Bluetooth headset is paired again, and a PulseAudio sink
 * changes its name with the device. Opening such an id fails with "not found".
 *
 * This unit answers the questions that decision needs - what to do with a
 * loaded selection, when to look for a waiting device again, and how long to
 * wait before repeating an open that failed (a busy endpoint) - without any
 * OBS dependency, so all of them are unit-tested standalone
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

#ifdef __cplusplus
extern "C" {
#endif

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
 * is the time of the previous look (0 = never, which is due immediately) and
 * @p interval_ns the delay that applies to it (a pending selection checks the
 * list once a second, a failed open backs off, see
 * master_mix_device_open_retry_delay_ns). A clock that moved backwards counts
 * as due instead of blocking the check until it catches up.
 */
bool master_mix_device_retry_due(uint64_t now_ns, uint64_t last_check_ns,
				 uint64_t interval_ns);

/**
 * Upper bound for master_mix_device_open_retry_delay_ns().
 *
 * A device that cannot be opened at all (an endpoint whose shared-mode format
 * this backend refuses, a driver that stays broken) must not occupy the UI
 * thread every second for a whole session, so the delay stops growing here.
 */
#define MASTER_MIX_DEVICE_OPEN_RETRY_MAX_NS 60000000000ULL

/**
 * How long to wait before repeating an open that failed, @p attempt being the
 * number of failures so far (0 for the first retry).
 *
 * Opening a device is not cheap - driver init, format negotiation, on
 * PulseAudio up to two seconds until the stream reports READY - so the delay
 * grows with every failure and stops at
 * MASTER_MIX_DEVICE_OPEN_RETRY_MAX_NS. The common reason for a failure is a
 * device another application holds in exclusive mode, and that can free up at
 * any moment: the first retry comes after a second, which makes a released
 * device feel immediate without hammering a busy one.
 */
uint64_t master_mix_device_open_retry_delay_ns(unsigned attempt);

/**
 * Whether two device ids name the same output.
 *
 * "default" is not an endpoint: it means "the device the system plays on right
 * now", and both sides of the monitoring comparison use it. @p default_id is
 * that endpoint as the backend resolved it (NULL when it could not be
 * resolved). Two ids that are both "default" match. A "default" against a
 * concrete id matches only when the concrete id is the resolved default - which
 * is the case where a Desktop Audio source on "Default" records the device the
 * bus is played on. Without a resolved default the pair is not a match: a
 * missing answer stays "unknown", it never becomes a guess.
 */
bool master_mix_device_same(const char *a, const char *b,
			    const char *default_id);

/**
 * Whether @p id is the "default" keyword (matched without case, NULL and ""
 * are not). A caller that compares several ids resolves the current default
 * endpoint only when at least one of them answers true here.
 */
bool master_mix_device_is_default(const char *id);

/**
 * Bit flags returned by master_mix_device_loop_paths(): which playback path of
 * the master bus reaches the device a Desktop Audio source records.
 */
enum master_mix_loop_path {
	MASTER_MIX_LOOP_PATH_NONE = 0,
	/** OBS monitoring plays the bus on the device (Monitor Master Bus). */
	MASTER_MIX_LOOP_PATH_MONITORING = 1 << 0,
	/** The direct output device plays the bus on the device. */
	MASTER_MIX_LOOP_PATH_OUTPUT = 1 << 1,
	/** A per-track monitor output plays on the device. */
	MASTER_MIX_LOOP_PATH_SEND = 1 << 2,
};

/**
 * Which playback paths close the loop for one source.
 *
 * @param source_device  the device a Desktop Audio source captures;
 * @param monitor_id     the OBS monitoring device (NULL or "" when monitoring
 *                       is off);
 * @param output_id      the direct output device (NULL or "" when it is off);
 * @param default_id     the current default endpoint, as resolved by the
 *                       backend (NULL when it could not be resolved).
 *
 * Each side is compared with master_mix_device_same(), so a "default" on the
 * source side and on a playback side resolves against the same endpoint.
 * Returns a combination of master_mix_loop_path flags; MASTER_MIX_LOOP_PATH_NONE
 * means the source closes no loop.
 */
unsigned master_mix_device_loop_paths(const char *source_device,
				      const char *monitor_id,
				      const char *output_id,
				      const char *default_id);

/**
 * Advances the once-per-appearance log state for the monitoring loop check.
 *
 * @param active  whether the loop is present right now;
 * @param logged  the caller's state, owned by the caller (false initially).
 *
 * Returns true exactly when a loop appears after it was gone (or on the first
 * check that finds one), which is when the OBS log should get its warning line.
 * A loop that stays does not repeat the line, and leaving the loop resets the
 * state so the next appearance is news again. A NULL @p logged reports false.
 */
bool master_mix_device_loop_should_log(bool active, bool *logged);

/**
 * Bit flags returned by master_mix_device_loop_actions(): the direct fixes
 * the dock offers at the monitoring loop warning.
 */
enum master_mix_loop_action {
	MASTER_MIX_LOOP_ACTION_NONE = 0,
	/** Uncheck Monitor Master Bus, so monitoring stops playing the bus. */
	MASTER_MIX_LOOP_ACTION_DISABLE_MONITORING = 1 << 0,
	/** Open OBS Settings so the Monitoring Device can be changed. */
	MASTER_MIX_LOOP_ACTION_CHANGE_MONITORING_DEVICE = 1 << 1,
};

/**
 * Which direct actions the loop warning offers for @p paths
 * (master_mix_loop_path flags).
 *
 * Both actions address the monitoring path, so they are offered exactly when
 * monitoring closes the loop. A loop through the direct output device keeps
 * the Output Device combo in the dock as its fix and offers no monitoring
 * action.
 */
unsigned master_mix_device_loop_actions(unsigned paths);

#ifdef __cplusplus
}
#endif
