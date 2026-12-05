/*
 * Master Audio Mix plugin for OBS Studio - the timer behind the device output
 *
 * Copyright (C) 2026 Steffen Brumm
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Starts the timer that calls master_mix_device_tick() on the UI thread.
 *
 * The device housekeeping - a selection waiting for a device that is not
 * connected, an open that has to be repeated because the endpoint was busy, a
 * device that disappeared while it was playing - used to run off the dock's
 * meter refresh. The dock only polls while it exists, so with the dock closed
 * nothing was retried at all: the output stayed silent until the user opened
 * the dock or picked the device again. The timer belongs to the module, so the
 * housekeeping runs for the whole session, dock or no dock.
 *
 * Call from obs_module_load() and stop it again before the master bus is torn
 * down: the tick uses the core, which does not survive master_mix_shutdown().
 */
void master_mix_start_device_timer(void);

/** Stops the timer started by master_mix_start_device_timer(); no-op when it
 *  was never started. */
void master_mix_stop_device_timer(void);

#ifdef __cplusplus
} /* extern "C" */
#endif
