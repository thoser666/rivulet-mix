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
 * Device output for the master bus. The interface (and the WASAPI
 * implementation) is modelled after exeldro's "Audio Monitor" plugin
 * (obs-audio-monitor), which is the battle-tested reference for pushing
 * OBS mix audio to an arbitrary audio device:
 *
 *  - device start when the output is created (UI thread), never inside the
 *    OBS audio callback,
 *  - resample from the OBS mix format (float planar, mix rate) to the
 *    device format (float interleaved, device rate),
 *  - push-mode WASAPI writes straight from the OBS audio thread
 *    (a 100 ms device buffer absorbs the ~21 ms block cadence),
 *  - a mutex with trylock so a busy device drops blocks instead of
 *    stalling the audio thread.
 *
 * The master gain/mute are applied by the core *before* audio reaches
 * this sink, so the device simply writes what it receives.
 */

#pragma once

#include <obs.h>
#include <media-io/audio-io.h>

#ifdef __cplusplus
extern "C" {
#endif

struct master_mix_output;

/**
 * Creates an output for the given device id and opens the device right away.
 * Call this from the UI thread: opening a device can block for a long time
 * (driver init, format negotiation), so it must never happen in the audio
 * callback.
 *
 * Returns NULL when the device could not be opened (unplugged, busy, renamed
 * endpoint, unusable mix format); the backend logs why. The caller needs that
 * distinction: an object that silently produces no audio is indistinguishable
 * from a working one at load time, which is how a failed device used to stay
 * invisible in the dock. A NULL/empty id is not an error - it means "no direct
 * output" and returns an object that the audio thread ignores.
 *
 * Supported ids: "default" (system default render endpoint) or an
 * endpoint id obtained from obs_enum_audio_monitoring_devices.
 */
struct master_mix_output *master_mix_output_create(const char *device_id);

void master_mix_output_destroy(struct master_mix_output *output);

/**
 * Pushes one block of planar float audio at the OBS mix rate. Never blocks:
 * the block is dropped when no device is open or the output lock stays busy
 * for more than a few milliseconds.
 */
void master_mix_output_audio(struct master_mix_output *output,
			     struct obs_audio_data *audio);

const char *master_mix_output_get_device_id(
	const struct master_mix_output *output);

/**
 * True once the backend has seen its device stop working: WASAPI reported the
 * endpoint invalidated or the audio service gone, or the PulseAudio stream left
 * the READY state or is no longer on the sink it was opened on - PulseAudio
 * moves a stream to another sink instead of terminating it when its sink is
 * removed.
 *
 * Set on the audio thread, read from the UI thread, and latched until the
 * output is destroyed - a broken client never becomes usable again. The core
 * turns it into a "device lost" message, retires this output and opens the
 * device again once it is back. The fallback backend never reports it, because
 * it has no device to lose.
 */
bool master_mix_output_lost(const struct master_mix_output *output);

/**
 * The endpoint the operating system plays on right now - the device an OBS
 * setting of "default" stands for - or NULL when the backend cannot tell (no
 * audio server, no endpoint, the query failed).
 *
 * A Desktop Audio source on "default" records this endpoint, and OBS opens it
 * for a monitoring device on "default", so resolving it turns the placeholder
 * into an id the loop check can compare - without opening a device.
 *
 * Returns a copy allocated with bstrdup; the caller frees it with bfree().
 * Call it from the UI thread: it creates a device enumerator (WASAPI) or asks
 * the audio server (PulseAudio), which can take a moment and must never happen
 * in the audio callback.
 */
char *master_mix_default_output_device_id(void);

#ifdef __cplusplus
}
#endif
