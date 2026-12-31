/*
 * Integration tests for the OBS-facing logic in src/master-mix.c.
 *
 * The real master-mix.c and its OBS-free modules run against the small OBS
 * API stubs in tests/obs-stubs: presets and their cursor, trim recall while
 * Trim All Sources is active, monitor-output lifecycle and retries, loop
 * detection through monitor outputs, and the settings round trip of the new
 * fields.
 *
 * Copyright (C) 2026 Steffen Brumm
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS
#endif

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "master-mix-dip.h"
#include "master-mix.h"
#include "master-mix-preset.h"
#include "obs-stub-control.h"
#include "obs-stub.h"

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond)                                                          \
	do {                                                                 \
		g_checks++;                                                  \
		if (!(cond)) {                                               \
			g_failures++;                                        \
			fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__,       \
				__LINE__, #cond);                            \
		}                                                            \
	} while (0)

#define CHECK_NEAR(a, b, eps)                                                \
	do {                                                                 \
		g_checks++;                                                  \
		const double _a = (a);                                       \
		const double _b = (b);                                       \
		if (fabs(_a - _b) > (eps)) {                                 \
			g_failures++;                                        \
			fprintf(stderr, "FAIL %s:%d: |%g - %g| > %g\n",     \
				__FILE__, __LINE__, _a, _b, (double)(eps));  \
		}                                                            \
	} while (0)

static const char *const kProfileDir = "/stub-profile";

static void setup(void)
{
	obs_stub_reset();
	obs_stub_set_profile_path(kProfileDir);
	obs_stub_set_time_ns(1000000000000ULL);
	CHECK(master_mix_init());
}

static void teardown(void)
{
	master_mix_shutdown();
	master_mix_free_settings();
	CHECK(obs_stub_live_outputs() == 0);
	obs_stub_reset();
}

static bool status_is(enum master_mix_status_kind kind,
		      enum master_mix_status_message message,
		      const char *detail)
{
	struct master_mix_status status;
	if (!master_mix_get_status(&status))
		return false;
	if (status.kind != kind || status.message != message)
		return false;
	return detail ? strcmp(status.detail, detail) == 0
		      : status.detail[0] == '\0';
}

static void set_preset_a_state(void)
{
	master_mix_set_gain(0.80f);
	master_mix_set_monitor_gain(0.60f);
	master_mix_set_muted(true);
	master_mix_set_limiter(true);
	master_mix_set_limiter_params(-3.0f, 150.0f);
	master_mix_set_compressor(true);
	master_mix_set_compressor_params(-20.0f, 5.0f, 15.0f, 300.0f);
	master_mix_set_ducking(true);
	master_mix_set_ducking_params(2, 4, 9.0f);
	master_mix_set_eq(true);
	master_mix_set_eq_band(0, true, 120.0f, 3.0f, 0.8f);
	master_mix_set_eq_band(2, true, 2500.0f, -6.0f, 2.5f);
	master_mix_set_eq_band(3, false, 4000.0f, 8.0f, 1.5f);
	master_mix_set_track_gain(2, 0.55f);
	master_mix_set_track_muted(4, true);
	master_mix_set_track_gain(0, 1.0f);
	master_mix_set_track_muted(0, false);
	master_mix_set_track_gain(1, 1.0f);
	master_mix_set_track_muted(1, false);
	master_mix_set_track_gain(3, 1.0f);
	master_mix_set_track_muted(3, false);
	master_mix_set_track_gain(4, 1.0f);
	master_mix_set_track_gain(5, 1.0f);
	master_mix_set_track_muted(5, false);
}

static void set_preset_b_state(void)
{
	master_mix_set_gain(1.20f);
	master_mix_set_monitor_gain(1.0f);
	master_mix_set_muted(false);
	master_mix_set_limiter(false);
	master_mix_set_limiter_params(-8.0f, 50.0f);
	master_mix_set_compressor(false);
	master_mix_set_compressor_params(-10.0f, 2.0f, 5.0f, 100.0f);
	master_mix_set_ducking(false);
	master_mix_set_ducking_params(0, 1, 3.0f);
	master_mix_set_eq(false);
	master_mix_set_eq_band(2, true, 800.0f, 4.5f, 1.2f);
	master_mix_set_eq_band(3, true, 4000.0f, 0.0f, 1.0f);
	master_mix_set_track_gain(2, 1.0f);
	master_mix_set_track_muted(4, false);
	master_mix_set_track_gain(0, 0.25f);
	master_mix_set_track_muted(0, true);
}

static void check_preset_a_controls(void)
{
	CHECK_NEAR(master_mix_get_gain(), 0.80, 1e-5);
	CHECK_NEAR(master_mix_get_monitor_gain(), 0.60, 1e-5);
	CHECK(master_mix_get_muted());
	CHECK(master_mix_get_limiter());
	float limiter_threshold = 0.0f, limiter_release = 0.0f;
	master_mix_get_limiter_params(&limiter_threshold, &limiter_release);
	CHECK_NEAR(limiter_threshold, -3.0, 1e-5);
	CHECK_NEAR(limiter_release, 150.0, 1e-5);
	CHECK(master_mix_get_compressor());
	float c_threshold = 0.0f, c_ratio = 0.0f, c_attack = 0.0f,
	      c_release = 0.0f;
	master_mix_get_compressor_params(&c_threshold, &c_ratio, &c_attack,
					 &c_release);
	CHECK_NEAR(c_threshold, -20.0, 1e-5);
	CHECK_NEAR(c_ratio, 5.0, 1e-5);
	CHECK_NEAR(c_attack, 15.0, 1e-5);
	CHECK_NEAR(c_release, 300.0, 1e-5);
	CHECK(master_mix_get_ducking());
	int d_trigger = -1, d_target = -1;
	float d_amount = 0.0f;
	master_mix_get_ducking_params(&d_trigger, &d_target, &d_amount);
	CHECK(d_trigger == 2);
	CHECK(d_target == 4);
	CHECK_NEAR(d_amount, 9.0, 1e-5);
	CHECK(master_mix_get_eq());
	{
		bool eq_on = false;
		float eq_freq = 0.0f, eq_gain = 0.0f, eq_q = 0.0f;
		master_mix_get_eq_band(0, &eq_on, &eq_freq, &eq_gain, &eq_q);
		CHECK(eq_on);
		CHECK_NEAR(eq_freq, 120.0, 1e-4);
		CHECK_NEAR(eq_gain, 3.0, 1e-5);
		CHECK_NEAR(eq_q, 0.8, 1e-5);
		master_mix_get_eq_band(2, &eq_on, &eq_freq, &eq_gain, &eq_q);
		CHECK(eq_on);
		CHECK_NEAR(eq_freq, 2500.0, 1e-2);
		CHECK_NEAR(eq_gain, -6.0, 1e-5);
		CHECK_NEAR(eq_q, 2.5, 1e-5);
		master_mix_get_eq_band(3, &eq_on, &eq_freq, &eq_gain, &eq_q);
		CHECK(!eq_on);
		CHECK_NEAR(eq_gain, 8.0, 1e-5);
	}
	CHECK_NEAR(master_mix_get_track_gain(2), 0.55, 1e-5);
	CHECK(master_mix_get_track_muted(4));
	CHECK(!master_mix_get_track_muted(0));
}

static void check_preset_b_controls(void)
{
	CHECK_NEAR(master_mix_get_gain(), 1.20, 1e-5);
	CHECK_NEAR(master_mix_get_monitor_gain(), 1.0, 1e-5);
	CHECK(!master_mix_get_muted());
	CHECK(!master_mix_get_limiter());
	float limiter_threshold = 0.0f, limiter_release = 0.0f;
	master_mix_get_limiter_params(&limiter_threshold, &limiter_release);
	CHECK_NEAR(limiter_threshold, -8.0, 1e-5);
	CHECK_NEAR(limiter_release, 50.0, 1e-5);
	CHECK(!master_mix_get_compressor());
	CHECK(!master_mix_get_ducking());
	CHECK(!master_mix_get_eq());
	{
		bool eq_on = true;
		float eq_freq = 0.0f, eq_gain = 0.0f, eq_q = 0.0f;
		master_mix_get_eq_band(2, &eq_on, &eq_freq, &eq_gain, &eq_q);
		CHECK(eq_on);
		CHECK_NEAR(eq_freq, 800.0, 1e-3);
		CHECK_NEAR(eq_gain, 4.5, 1e-5);
		CHECK_NEAR(eq_q, 1.2, 1e-5);
		master_mix_get_eq_band(3, &eq_on, &eq_freq, &eq_gain, &eq_q);
		CHECK(eq_on);
		CHECK_NEAR(eq_gain, 0.0, 1e-6);
	}
	CHECK_NEAR(master_mix_get_track_gain(2), 1.0, 1e-5);
	CHECK(!master_mix_get_track_muted(4));
	CHECK_NEAR(master_mix_get_track_gain(0), 0.25, 1e-5);
	CHECK(master_mix_get_track_muted(0));
}

static void test_preset_apply_and_cursor(void)
{
	setup();

	CHECK(master_mix_get_preset_count() == 0);
	CHECK(master_mix_get_preset_index() == 0);
	CHECK(!master_mix_apply_preset(0));
	CHECK(!master_mix_delete_preset(0));

	set_preset_a_state();
	const unsigned before_save = master_mix_get_revision();
	CHECK(master_mix_save_preset("Talk"));
	CHECK(master_mix_get_preset_count() == 1);
	CHECK(strcmp(master_mix_get_preset_name(0), "Talk") == 0);
	CHECK(master_mix_get_preset_index() == 0);
	CHECK(master_mix_get_revision() > before_save);

	set_preset_b_state();
	CHECK(master_mix_save_preset("Music"));
	CHECK(master_mix_get_preset_count() == 2);
	CHECK(strcmp(master_mix_get_preset_name(1), "Music") == 0);
	/* Saving moves the cursor to the saved preset. */
	CHECK(master_mix_get_preset_index() == 1);

	const unsigned before_apply = master_mix_get_revision();
	CHECK(master_mix_apply_preset(0));
	CHECK(master_mix_get_preset_index() == 0);
	CHECK(master_mix_get_revision() > before_apply);
	check_preset_a_controls();

	/* Hotkey stepping wraps in both directions and applies the state. */
	master_mix_hotkey_step_preset(1);
	CHECK(master_mix_get_preset_index() == 1);
	check_preset_b_controls();
	master_mix_hotkey_step_preset(1);
	CHECK(master_mix_get_preset_index() == 0);
	check_preset_a_controls();
	master_mix_hotkey_step_preset(-1);
	CHECK(master_mix_get_preset_index() == 1);
	check_preset_b_controls();
	CHECK(!master_mix_apply_preset(2));
	CHECK(master_mix_get_preset_index() == 1);

	/* Deleting an entry before the cursor moves the cursor down with it. */
	CHECK(master_mix_delete_preset(0));
	CHECK(master_mix_get_preset_count() == 1);
	CHECK(strcmp(master_mix_get_preset_name(0), "Music") == 0);
	CHECK(master_mix_get_preset_index() == 0);

	/* Deleting the last entry resets the cursor and reports no preset. */
	CHECK(master_mix_delete_preset(0));
	CHECK(master_mix_get_preset_count() == 0);
	CHECK(master_mix_get_preset_index() == 0);
	CHECK(strcmp(master_mix_get_preset_name(0), "") == 0);
	CHECK(!master_mix_delete_preset(0));

	/* A name that cannot be stored changes neither count nor cursor. */
	char long_name[MASTER_MIX_PRESET_NAME_MAX + 8];
	memset(long_name, 'x', sizeof(long_name) - 1);
	long_name[sizeof(long_name) - 1] = '\0';
	CHECK(!master_mix_save_preset(long_name));
	CHECK(master_mix_get_preset_count() == 0);
	CHECK(master_mix_get_preset_index() == 0);

	teardown();
}

static void test_trim_recall_on_preset_apply(void)
{
	setup();
	struct obs_source *mic = obs_stub_add_source(
		"audio_source", "Mic", "uuid-mic", "", 1, 0.8f,
		OBS_SOURCE_AUDIO, true);
	struct obs_source *music = obs_stub_add_source(
		"audio_source", "Music", "uuid-music", "", 2, 0.4f,
		OBS_SOURCE_AUDIO, true);
	CHECK(mic != NULL);
	CHECK(music != NULL);

	/* Two presets with different master gains, saved while trim is off. */
	master_mix_set_gain(1.0f);
	CHECK(master_mix_save_preset("Loud"));
	master_mix_set_gain(0.5f);
	CHECK(master_mix_save_preset("Quiet"));
	master_mix_set_gain(1.0f);
	CHECK(!master_mix_get_trim_mode());

	master_mix_set_trim_mode(true);
	CHECK(master_mix_get_trim_mode());
	/* Every routed source is tracked with its own volume as base volume
	 * (the fader is at 100 %, so nothing changes yet). */
	CHECK_NEAR(obs_stub_source_volume(mic), 0.8, 1e-4);
	CHECK_NEAR(obs_stub_source_volume(music), 0.4, 1e-4);

	/* Applying a preset in trim mode must move the sources with the
	 * preset's master gain, not just bypass the bus. */
	CHECK(master_mix_apply_preset(1)); /* Quiet = 0.5 */
	CHECK_NEAR(master_mix_get_gain(), 0.5, 1e-5);
	CHECK_NEAR(obs_stub_source_volume(mic), 0.4, 1e-4);
	CHECK_NEAR(obs_stub_source_volume(music), 0.2, 1e-4);

	CHECK(master_mix_apply_preset(0)); /* Loud = 1.0 */
	CHECK_NEAR(obs_stub_source_volume(mic), 0.8, 1e-4);
	CHECK_NEAR(obs_stub_source_volume(music), 0.4, 1e-4);

	/* The hotkey path uses the same recall rule. */
	master_mix_hotkey_step_preset(1); /* Loud(0) -> Quiet(1) */
	CHECK(master_mix_get_preset_index() == 1);
	CHECK_NEAR(master_mix_get_gain(), 0.5, 1e-5);
	CHECK_NEAR(obs_stub_source_volume(mic), 0.4, 1e-4);
	CHECK_NEAR(obs_stub_source_volume(music), 0.2, 1e-4);

	/* Leaving trim mode restores the original faders. */
	master_mix_set_trim_mode(false);
	CHECK(!master_mix_get_trim_mode());
	CHECK_NEAR(obs_stub_source_volume(mic), 0.8, 1e-4);
	CHECK_NEAR(obs_stub_source_volume(music), 0.4, 1e-4);

	teardown();
}

static void test_monitor_send_lifecycle_and_retry(void)
{
	setup();
	obs_stub_add_endpoint("Device A", "devA");
	obs_stub_add_endpoint("Device B", "devB");

	struct master_mix_monitor_output configs[MASTER_MIX_MAX_MONITOR_OUTPUTS];
	CHECK(master_mix_get_monitor_outputs(configs,
					     MASTER_MIX_MAX_MONITOR_OUTPUTS) ==
	      0);

	/* Opening fails: the send is kept, retried, and the status names it. */
	obs_stub_fail_output("devA", true);
	const unsigned before_add = master_mix_get_revision();
	CHECK(master_mix_add_monitor_output("devA", 2, 0.75f));
	CHECK(master_mix_get_revision() > before_add);
	CHECK(master_mix_get_monitor_outputs(configs,
					     MASTER_MIX_MAX_MONITOR_OUTPUTS) ==
	      1);
	CHECK(strcmp(configs[0].device, "devA") == 0);
	CHECK(configs[0].track == 2);
	CHECK_NEAR(configs[0].gain, 0.75, 1e-5);
	CHECK(status_is(MASTER_MIX_STATUS_ERROR,
			MASTER_MIX_STATUS_MESSAGE_DEVICE_FAILED, "devA"));
	CHECK(obs_stub_outputs_created() == 0);

	/* Not due yet: no open attempt. */
	struct master_mix_status status;
	obs_stub_advance_time_ns(500000000ULL);
	master_mix_device_tick();
	CHECK(obs_stub_outputs_created() == 0);
	CHECK(status_is(MASTER_MIX_STATUS_ERROR,
			MASTER_MIX_STATUS_MESSAGE_DEVICE_FAILED, "devA"));

	/* A retry that still fails does not bring a dismissed message back. */
	master_mix_clear_status();
	obs_stub_advance_time_ns(600000000ULL);
	master_mix_device_tick();
	CHECK(obs_stub_outputs_created() == 0);
	CHECK(!master_mix_get_status(&status));

	/* Device becomes available: the retry opens it and clears the error. */
	obs_stub_fail_output("devA", false);
	obs_stub_advance_time_ns(1000000000ULL);
	master_mix_device_tick();
	CHECK(obs_stub_outputs_created() == 1);
	CHECK(!master_mix_get_status(&status));

	/* Device stops working: warning, reopen once it is back. */
	obs_stub_mark_output_lost("devA");
	master_mix_device_tick();
	CHECK(status_is(MASTER_MIX_STATUS_WARNING,
			MASTER_MIX_STATUS_MESSAGE_DEVICE_LOST, "devA"));

	obs_stub_fail_output("devA", true);
	obs_stub_advance_time_ns(1000000000ULL);
	master_mix_device_tick();
	CHECK(status_is(MASTER_MIX_STATUS_ERROR,
			MASTER_MIX_STATUS_MESSAGE_DEVICE_FAILED, "devA"));
	CHECK(obs_stub_outputs_created() == 1);
	master_mix_clear_status();
	obs_stub_advance_time_ns(2000000000ULL);
	master_mix_device_tick();
	CHECK(!master_mix_get_status(&status));
	CHECK(obs_stub_outputs_created() == 1);

	obs_stub_fail_output("devA", false);
	obs_stub_advance_time_ns(2000000000ULL);
	master_mix_device_tick();
	CHECK(!master_mix_get_status(&status));
	CHECK(obs_stub_outputs_created() == 2);

	/* Same device, new track/gain: update in place, no reopen. */
	CHECK(master_mix_update_monitor_output(0, "devA", 3, 0.5f));
	CHECK(obs_stub_outputs_created() == 2);
	CHECK(master_mix_get_monitor_outputs(configs,
					     MASTER_MIX_MAX_MONITOR_OUTPUTS) ==
	      1);
	CHECK(configs[0].track == 3);
	CHECK_NEAR(configs[0].gain, 0.5, 1e-5);

	/* New device reopens the slot; the replaced output is destroyed right
	 * away on the UI thread, not left for the audio thread. */
	CHECK(master_mix_update_monitor_output(0, "devB", 3, 0.5f));
	CHECK(obs_stub_outputs_created() == 3);
	CHECK(obs_stub_outputs_destroyed() == 2);
	CHECK(obs_stub_live_outputs() == 1);
	CHECK(master_mix_get_monitor_outputs(configs,
					     MASTER_MIX_MAX_MONITOR_OUTPUTS) ==
	      1);
	CHECK(strcmp(configs[0].device, "devB") == 0);

	/* Up to four sends, then add is refused. */
	CHECK(master_mix_add_monitor_output("devA", 1, 1.0f));
	CHECK(master_mix_add_monitor_output("devB", 0, 0.5f));
	CHECK(master_mix_add_monitor_output("devA", 1, 1.0f));
	CHECK(!master_mix_add_monitor_output("devB", 0, 0.5f));
	CHECK(obs_stub_outputs_created() == 6);
	CHECK(obs_stub_outputs_destroyed() == 2);
	CHECK(obs_stub_live_outputs() == 4);
	CHECK(master_mix_get_monitor_outputs(configs,
					     MASTER_MIX_MAX_MONITOR_OUTPUTS) ==
	      4);

	/* Changing one send's device reopens only that send: one create and
	 * one destroy, the other three outputs stay open. */
	CHECK(master_mix_update_monitor_output(2, "devA", 0, 0.5f));
	CHECK(obs_stub_outputs_created() == 7);
	CHECK(obs_stub_outputs_destroyed() == 3);
	CHECK(obs_stub_live_outputs() == 4);
	CHECK(master_mix_get_monitor_outputs(configs,
					     MASTER_MIX_MAX_MONITOR_OUTPUTS) ==
	      4);
	CHECK(strcmp(configs[0].device, "devB") == 0);
	CHECK(strcmp(configs[2].device, "devA") == 0);

	/* Removing shifts later sends down, frees a slot again, and closes only
	 * the removed output. */
	CHECK(!master_mix_update_monitor_output(4, "devA", 0, 1.0f));
	CHECK(master_mix_remove_monitor_output(1));
	CHECK(obs_stub_outputs_created() == 7);
	CHECK(obs_stub_outputs_destroyed() == 4);
	CHECK(obs_stub_live_outputs() == 3);
	CHECK(master_mix_get_monitor_outputs(configs,
					     MASTER_MIX_MAX_MONITOR_OUTPUTS) ==
	      3);
	CHECK(strcmp(configs[1].device, "devA") == 0);
	CHECK(configs[1].track == 0);
	CHECK(strcmp(configs[2].device, "devA") == 0);
	CHECK(configs[2].track == 1);
	CHECK(!master_mix_remove_monitor_output(3));

	CHECK(master_mix_remove_monitor_output(0));
	CHECK(master_mix_remove_monitor_output(0));
	CHECK(master_mix_remove_monitor_output(0));
	CHECK(obs_stub_outputs_destroyed() == 7);
	CHECK(obs_stub_live_outputs() == 0);
	CHECK(master_mix_get_monitor_outputs(configs,
					     MASTER_MIX_MAX_MONITOR_OUTPUTS) ==
	      0);
	CHECK(master_mix_add_monitor_output("devA", 0, 1.0f));
	CHECK(obs_stub_outputs_created() == 8);
	CHECK(obs_stub_outputs_destroyed() == 7);
	CHECK(obs_stub_live_outputs() == 1);

	teardown();
}

static void test_loop_detection_with_monitor_outputs(void)
{
	setup();
	obs_stub_add_endpoint("Loop Device", "devLoop");
	obs_stub_add_endpoint("Other Device", "devOther");
	obs_stub_add_source("wasapi_output_capture", "Desktop Audio",
			    "uuid-desktop", "devLoop", 1, 1.0f,
			    OBS_SOURCE_AUDIO, true);

	struct master_mix_monitor_loop loop;
	CHECK(!master_mix_get_monitor_loop(&loop));

	/* A monitor output on another device does not close the loop. */
	CHECK(master_mix_add_monitor_output("devOther", 0, 1.0f));
	master_mix_refresh_monitor_loop();
	CHECK(!master_mix_get_monitor_loop(&loop));

	/* A monitor output on the recorded device is the SEND path. */
	CHECK(master_mix_add_monitor_output("devLoop", 1, 1.0f));
	master_mix_refresh_monitor_loop();
	CHECK(master_mix_get_monitor_loop(&loop));
	CHECK(loop.paths == MASTER_MIX_LOOP_PATH_SEND);
	CHECK(strcmp(loop.source, "Desktop Audio") == 0);
	CHECK(strcmp(loop.device, "Loop Device") == 0);

	CHECK(master_mix_remove_monitor_output(1));
	master_mix_refresh_monitor_loop();
	CHECK(!master_mix_get_monitor_loop(&loop));

	/* Monitoring on the recorded device is the MONITORING path. */
	master_mix_set_monitoring(true);
	obs_stub_set_monitoring_device("devLoop");
	master_mix_refresh_monitor_loop();
	CHECK(master_mix_get_monitor_loop(&loop));
	CHECK(loop.paths == MASTER_MIX_LOOP_PATH_MONITORING);

	/* Plus the direct output device: both standard paths. */
	master_mix_set_output_device("devLoop");
	master_mix_refresh_monitor_loop();
	CHECK(master_mix_get_monitor_loop(&loop));
	CHECK(loop.paths == (MASTER_MIX_LOOP_PATH_MONITORING |
			     MASTER_MIX_LOOP_PATH_OUTPUT));

	/* Only the output device remains. */
	master_mix_set_monitoring(false);
	master_mix_refresh_monitor_loop();
	CHECK(master_mix_get_monitor_loop(&loop));
	CHECK(loop.paths == MASTER_MIX_LOOP_PATH_OUTPUT);

	master_mix_set_output_device("");
	master_mix_refresh_monitor_loop();
	CHECK(!master_mix_get_monitor_loop(&loop));

	/* With a send back on devLoop the loop returns. */
	CHECK(master_mix_add_monitor_output("devLoop", 2, 0.8f));
	master_mix_refresh_monitor_loop();
	CHECK(master_mix_get_monitor_loop(&loop));
	CHECK(loop.paths == MASTER_MIX_LOOP_PATH_SEND);

	teardown();
}

static void set_roundtrip_top_level(void)
{
	master_mix_set_gain(0.61f);
	master_mix_set_monitor_gain(0.55f);
	master_mix_set_muted(false);
	master_mix_set_limiter(true);
	master_mix_set_limiter_params(-4.5f, 300.0f);
	master_mix_set_compressor(true);
	master_mix_set_compressor_params(-15.0f, 3.5f, 12.0f, 450.0f);
	master_mix_set_ducking(true);
	master_mix_set_ducking_params(1, 3, 7.5f);
	master_mix_set_eq(true);
	master_mix_set_eq_band(0, true, 90.0f, 4.0f, 0.6f);
	master_mix_set_eq_band(1, false, 300.0f, -2.0f, 1.5f);
	master_mix_set_eq_band(2, true, 2000.0f, -5.5f, 3.0f);
	master_mix_set_eq_band(3, true, 5000.0f, 2.0f, 0.8f);
	master_mix_set_eq_band(4, true, 10000.0f, -1.5f, 0.7f);
	const float gains[MASTER_MIX_MAX_TRACKS] = {0.11f, 0.22f, 0.33f,
						    0.44f, 0.55f, 0.66f};
	for (int i = 0; i < MASTER_MIX_MAX_TRACKS; i++) {
		master_mix_set_track_gain(i, gains[i]);
		master_mix_set_track_muted(i, i == 2 || i == 5);
	}
	master_mix_set_meter_mode(1);
	master_mix_set_monitoring(true);
	master_mix_set_output_device("devOut");
	master_mix_set_record_dir("/tmp/rivulet-recordings");
	master_mix_set_record_format(MASTER_MIX_RECORD_FORMAT_PCM24);
	CHECK(master_mix_add_monitor_output("devA", 3, 0.6f));
	CHECK(master_mix_add_monitor_output("devB", 5, 1.2f));
}

static void test_settings_roundtrip_new_fields(void)
{
	setup();
	obs_stub_add_endpoint("Device A", "devA");
	obs_stub_add_endpoint("Device B", "devB");
	obs_stub_add_endpoint("Device Out", "devOut");

	set_preset_a_state();
	master_mix_set_meter_mode(2);
	CHECK(master_mix_save_preset("A"));
	set_preset_b_state();
	master_mix_set_track_muted(0, true);
	CHECK(master_mix_save_preset("B"));

	set_roundtrip_top_level();
	master_mix_save_settings();

	/* The stored data contains the new fields before any reload. */
	struct obs_data *saved = obs_stub_saved_data(kProfileDir);
	CHECK(saved != NULL);
	if (saved) {
		CHECK_NEAR(obs_data_get_double(saved, "gain"), 0.61, 1e-4);
		CHECK(obs_data_get_bool(saved, "limiter"));
		CHECK_NEAR(obs_data_get_double(saved, "limiter_threshold_db"),
			   -4.5, 1e-4);
		CHECK_NEAR(obs_data_get_double(saved, "limiter_release_ms"),
			   300.0, 1e-4);
		CHECK(obs_data_get_bool(saved, "compressor"));
		CHECK_NEAR(obs_data_get_double(saved, "compressor_threshold_db"),
			   -15.0, 1e-4);
		CHECK_NEAR(obs_data_get_double(saved, "compressor_ratio"),
			   3.5, 1e-4);
		CHECK_NEAR(obs_data_get_double(saved, "compressor_attack_ms"),
			   12.0, 1e-4);
		CHECK_NEAR(obs_data_get_double(saved, "compressor_release_ms"),
			   450.0, 1e-4);
		CHECK(obs_data_get_bool(saved, "ducking"));
		CHECK(obs_data_get_int(saved, "duck_trigger_track") == 1);
		CHECK(obs_data_get_int(saved, "duck_target_track") == 3);
		CHECK_NEAR(obs_data_get_double(saved, "duck_amount_db"), 7.5,
			   1e-4);
		CHECK(obs_data_get_bool(saved, "eq_enabled"));
		obs_data_array_t *eq_on = obs_data_get_array(
			saved, "eq_band_enabled");
		CHECK(obs_data_array_count(eq_on) == MASTER_MIX_EQ_BANDS);
		if (eq_on) {
			obs_data_t *item = obs_data_array_item(eq_on, 1);
			CHECK(!obs_data_get_bool(item, "v"));
			obs_data_release(item);
			obs_data_array_release(eq_on);
		}
		obs_data_array_t *eq_freq = obs_data_get_array(
			saved, "eq_band_frequency_hz");
		CHECK(obs_data_array_count(eq_freq) == MASTER_MIX_EQ_BANDS);
		if (eq_freq) {
			obs_data_t *item = obs_data_array_item(eq_freq, 2);
			CHECK_NEAR(obs_data_get_double(item, "v"), 2000.0,
				   1e-3);
			obs_data_release(item);
			obs_data_array_release(eq_freq);
		}
		obs_data_array_t *eq_gain = obs_data_get_array(
			saved, "eq_band_gain_db");
		CHECK(obs_data_array_count(eq_gain) == MASTER_MIX_EQ_BANDS);
		if (eq_gain) {
			obs_data_t *item = obs_data_array_item(eq_gain, 2);
			CHECK_NEAR(obs_data_get_double(item, "v"), -5.5,
				   1e-4);
			obs_data_release(item);
			obs_data_array_release(eq_gain);
		}
		obs_data_array_t *eq_q = obs_data_get_array(
			saved, "eq_band_q");
		CHECK(obs_data_array_count(eq_q) == MASTER_MIX_EQ_BANDS);
		if (eq_q) {
			obs_data_t *item = obs_data_array_item(eq_q, 4);
			CHECK_NEAR(obs_data_get_double(item, "v"), 0.7, 1e-4);
			obs_data_release(item);
			obs_data_array_release(eq_q);
		}
		CHECK(obs_data_get_int(saved, "meter_mode") == 1);
		CHECK(obs_data_get_bool(saved, "monitoring"));
		CHECK(strcmp(obs_data_get_string(saved, "output_device"),
			     "devOut") == 0);
		CHECK(strcmp(obs_data_get_string(saved, "record_dir"),
			     "/tmp/rivulet-recordings") == 0);
		CHECK(obs_data_get_int(saved, "record_format") == 1);
		/* Preset B was saved last, so the cursor points at it. */
		CHECK(obs_data_get_int(saved, "preset_index") == 1);

		obs_data_array_t *gains = obs_data_get_array(saved,
							     "track_gain");
		CHECK(obs_data_array_count(gains) == MASTER_MIX_PRESET_TRACKS);
		if (gains) {
			obs_data_t *item = obs_data_array_item(gains, 4);
			CHECK_NEAR(obs_data_get_double(item, "v"), 0.55,
				   1e-4);
			obs_data_release(item);
			obs_data_array_release(gains);
		}
		obs_data_array_t *muted = obs_data_get_array(saved,
							      "track_muted");
		CHECK(obs_data_array_count(muted) ==
		      MASTER_MIX_PRESET_TRACKS);
		if (muted) {
			obs_data_t *item = obs_data_array_item(muted, 5);
			CHECK(obs_data_get_bool(item, "v"));
			obs_data_release(item);
			obs_data_array_release(muted);
		}
		obs_data_array_t *presets = obs_data_get_array(saved,
							       "presets");
		CHECK(obs_data_array_count(presets) == 2);
		if (presets) {
			obs_data_t *item = obs_data_array_item(presets, 1);
			CHECK(strcmp(obs_data_get_string(item, "name"),
				     "B") == 0);
			CHECK(obs_data_get_bool(item, "ducking") == false);
			CHECK(obs_data_get_bool(item, "eq_enabled") == false);
			obs_data_release(item);
			obs_data_array_release(presets);
		}
		obs_data_array_t *sends = obs_data_get_array(
			saved, "monitor_outputs");
		CHECK(obs_data_array_count(sends) == 2);
		if (sends) {
			obs_data_t *item = obs_data_array_item(sends, 1);
			CHECK(strcmp(obs_data_get_string(item, "device"),
				     "devB") == 0);
			CHECK(obs_data_get_int(item, "track") == 5);
			CHECK_NEAR(obs_data_get_double(item, "gain"), 1.2,
				   1e-4);
			obs_data_release(item);
			obs_data_array_release(sends);
		}
	}

	/* Reload into a fresh bus from the same stored settings. */
	master_mix_shutdown();
	master_mix_free_settings();
	CHECK(obs_stub_live_outputs() == 0);
	CHECK(master_mix_init());
	master_mix_load_settings();

	CHECK_NEAR(master_mix_get_gain(), 0.61, 1e-4);
	CHECK_NEAR(master_mix_get_monitor_gain(), 0.55, 1e-4);
	CHECK(!master_mix_get_muted());
	CHECK(master_mix_get_limiter());
	float threshold = 0.0f, release = 0.0f;
	master_mix_get_limiter_params(&threshold, &release);
	CHECK_NEAR(threshold, -4.5, 1e-4);
	CHECK_NEAR(release, 300.0, 1e-4);
	CHECK(master_mix_get_compressor());
	float c_threshold = 0.0f, c_ratio = 0.0f, c_attack = 0.0f,
	      c_release = 0.0f;
	master_mix_get_compressor_params(&c_threshold, &c_ratio, &c_attack,
					 &c_release);
	CHECK_NEAR(c_threshold, -15.0, 1e-4);
	CHECK_NEAR(c_ratio, 3.5, 1e-4);
	CHECK_NEAR(c_attack, 12.0, 1e-4);
	CHECK_NEAR(c_release, 450.0, 1e-4);
	CHECK(master_mix_get_ducking());
	int d_trigger = -1, d_target = -1;
	float d_amount = 0.0f;
	master_mix_get_ducking_params(&d_trigger, &d_target, &d_amount);
	CHECK(d_trigger == 1);
	CHECK(d_target == 3);
	CHECK_NEAR(d_amount, 7.5, 1e-4);
	CHECK(master_mix_get_eq());
	{
		bool eq_on = false;
		float eq_freq = 0.0f, eq_gain = 0.0f, eq_q = 0.0f;
		master_mix_get_eq_band(0, &eq_on, &eq_freq, &eq_gain, &eq_q);
		CHECK(eq_on);
		CHECK_NEAR(eq_freq, 90.0, 1e-3);
		CHECK_NEAR(eq_gain, 4.0, 1e-5);
		CHECK_NEAR(eq_q, 0.6, 1e-5);
		master_mix_get_eq_band(1, &eq_on, &eq_freq, &eq_gain, &eq_q);
		CHECK(!eq_on);
		CHECK_NEAR(eq_freq, 300.0, 1e-3);
		CHECK_NEAR(eq_gain, -2.0, 1e-5);
		CHECK_NEAR(eq_q, 1.5, 1e-5);
		master_mix_get_eq_band(2, &eq_on, &eq_freq, &eq_gain, &eq_q);
		CHECK(eq_on);
		CHECK_NEAR(eq_freq, 2000.0, 1e-2);
		CHECK_NEAR(eq_gain, -5.5, 1e-5);
		CHECK_NEAR(eq_q, 3.0, 1e-5);
		master_mix_get_eq_band(4, &eq_on, &eq_freq, &eq_gain, &eq_q);
		CHECK(eq_on);
		CHECK_NEAR(eq_freq, 10000.0, 1e-2);
		CHECK_NEAR(eq_gain, -1.5, 1e-5);
		CHECK_NEAR(eq_q, 0.7, 1e-5);
	}
	const float expected_gains[MASTER_MIX_MAX_TRACKS] = {
		0.11f, 0.22f, 0.33f, 0.44f, 0.55f, 0.66f};
	for (int i = 0; i < MASTER_MIX_MAX_TRACKS; i++) {
		CHECK_NEAR(master_mix_get_track_gain(i), expected_gains[i],
			   1e-4);
		CHECK(master_mix_get_track_muted(i) == (i == 2 || i == 5));
	}
	CHECK(master_mix_get_meter_mode() == 1);
	CHECK(master_mix_get_monitoring());
	CHECK(strcmp(master_mix_get_output_device(), "devOut") == 0);
	CHECK(strcmp(master_mix_get_record_dir(),
		     "/tmp/rivulet-recordings") == 0);
	CHECK(master_mix_get_record_format() == MASTER_MIX_RECORD_FORMAT_PCM24);
	CHECK(obs_stub_live_outputs() > 0);

	struct master_mix_monitor_output configs[MASTER_MIX_MAX_MONITOR_OUTPUTS];
	CHECK(master_mix_get_monitor_outputs(configs,
					     MASTER_MIX_MAX_MONITOR_OUTPUTS) ==
	      2);
	CHECK(strcmp(configs[0].device, "devA") == 0);
	CHECK(configs[0].track == 3);
	CHECK_NEAR(configs[0].gain, 0.6, 1e-4);
	CHECK(strcmp(configs[1].device, "devB") == 0);
	CHECK(configs[1].track == 5);
	CHECK_NEAR(configs[1].gain, 1.2, 1e-4);

	CHECK(master_mix_get_preset_count() == 2);
	CHECK(strcmp(master_mix_get_preset_name(0), "A") == 0);
	CHECK(strcmp(master_mix_get_preset_name(1), "B") == 0);
	/* The selected preset comes back with the profile. */
	CHECK(master_mix_get_preset_index() == 1);

	/* Presets still carry their complete state after the reload. */
	CHECK(master_mix_apply_preset(0));
	check_preset_a_controls();
	CHECK(master_mix_apply_preset(1));
	check_preset_b_controls();
	/* Presets do not overwrite meter mode or monitor outputs. */
	CHECK(master_mix_get_meter_mode() == 1);
	CHECK(master_mix_get_monitor_outputs(configs,
					     MASTER_MIX_MAX_MONITOR_OUTPUTS) ==
	      2);

	/* Bad values in the saved file are clamped on load. */
	saved = obs_stub_saved_data(kProfileDir);
	CHECK(saved != NULL);
	if (saved) {
		obs_data_set_int(saved, "meter_mode", -5);
		obs_data_set_int(saved, "preset_index", 99);
		obs_data_set_int(saved, "record_format", 99);
		obs_data_array_t *presets = obs_data_get_array(
			saved, "presets");
		if (presets) {
			obs_data_t *item = obs_data_array_item(presets, 0);
			obs_data_set_double(item, "gain", 9.0);
			obs_data_release(item);
			obs_data_array_release(presets);
		}
		obs_data_array_t *sends = obs_data_get_array(
			saved, "monitor_outputs");
		if (sends) {
			obs_data_t *item = obs_data_array_item(sends, 0);
			obs_data_set_int(item, "track", 99);
			obs_data_set_double(item, "gain", 9.0);
			obs_data_release(item);
			obs_data_array_release(sends);
		}
	}

	master_mix_shutdown();
	master_mix_free_settings();
	CHECK(obs_stub_live_outputs() == 0);
	CHECK(master_mix_init());
	master_mix_load_settings();
	CHECK(master_mix_get_meter_mode() == 0);
	/* Out-of-range recorder formats are clamped instead of rejected. */
	CHECK(master_mix_get_record_format() == MASTER_MIX_RECORD_FORMAT_PCM16);
	CHECK(strcmp(master_mix_get_record_dir(),
		     "/tmp/rivulet-recordings") == 0);
	/* A preset index without a preset behind it falls back to the first. */
	CHECK(master_mix_get_preset_index() == 0);
	CHECK(master_mix_get_monitor_outputs(configs,
					     MASTER_MIX_MAX_MONITOR_OUTPUTS) ==
	      2);
	CHECK(configs[0].track == MASTER_MIX_MAX_TRACKS - 1);
	CHECK_NEAR(configs[0].gain, 1.5, 1e-4);
	CHECK(master_mix_apply_preset(0));
	CHECK_NEAR(master_mix_get_gain(), 1.5, 1e-4);

	teardown();
}

/* ---------------------------------------------------------------------- */
/* Clipping indicator: the output of the bus chain                         */
/* ---------------------------------------------------------------------- */

#define FEED_FRAMES AUDIO_OUTPUT_FRAMES
#define FEED_CHANNELS 2

/* Delivers one full audio cycle the way libobs does (all six mixes, same
 * timestamp) with @p level on track 0 and silence on the other tracks.
 * Returns the timestamp for the next cycle. */
static uint64_t feed_cycle_n(float level, uint64_t timestamp, uint32_t frames)
{
	float blocks[MASTER_MIX_MAX_TRACKS][FEED_CHANNELS * FEED_FRAMES];
	for (int m = 0; m < MASTER_MIX_MAX_TRACKS; m++) {
		for (uint32_t i = 0; i < FEED_CHANNELS * frames; i++)
			blocks[m][i] = (m == 0) ? level : 0.0f;
	}
	for (size_t m = 0; m < MASTER_MIX_MAX_TRACKS; m++)
		obs_stub_feed_mix_block(m, blocks[m], FEED_CHANNELS, frames,
					timestamp);
	return timestamp + 1000000;
}

static uint64_t feed_cycle(float level, uint64_t timestamp)
{
	return feed_cycle_n(level, timestamp, FEED_FRAMES);
}

static void test_gain_ramps_are_click_free(void)
{
	setup();
	master_mix_set_gain(1.0f);
	uint64_t ts = 5000000000ULL;
	struct master_mix_levels lv;

	/* 256-frame cycles (5.3 ms at 48 kHz): one block is shorter than the
	 * 10 ms ramp, so a mute is heard fading over more than one block. */
	ts = feed_cycle_n(0.5f, ts, 256);
	master_mix_get_levels(&lv);
	CHECK_NEAR(lv.peak, 0.5, 1e-6);

	master_mix_set_muted(true);
	ts = feed_cycle_n(0.5f, ts, 256);
	master_mix_get_levels(&lv);
	/* One block after the mute: still audible, but already lower. */
	CHECK(lv.peak > 0.0f);
	CHECK(lv.peak < 0.5f);

	/* The ramp finishes inside the next block (480 samples total); the
	 * block after that is silent. */
	ts = feed_cycle_n(0.5f, ts, 256);
	ts = feed_cycle_n(0.5f, ts, 256);
	master_mix_get_levels(&lv);
	CHECK(lv.peak == 0.0f);
	CHECK(lv.rms == 0.0f);

	/* Unmute: fades back to the stored fader value instead of jumping. */
	master_mix_set_muted(false);
	ts = feed_cycle_n(0.5f, ts, 256);
	master_mix_get_levels(&lv);
	CHECK(lv.peak > 0.0f);
	CHECK(lv.peak < 0.5f);
	ts = feed_cycle_n(0.5f, ts, 256);
	ts = feed_cycle_n(0.5f, ts, 256);
	master_mix_get_levels(&lv);
	CHECK_NEAR(lv.peak, 0.5, 1e-6);

	/* A restored profile is applied at its target on the first block,
	 * with no fade-in at startup. */
	master_mix_set_gain(0.4f);
	master_mix_save_settings();
	master_mix_set_gain(1.0f);
	master_mix_load_settings();
	CHECK_NEAR(master_mix_get_gain(), 0.4, 1e-5);
	ts = feed_cycle_n(0.5f, ts, 256);
	master_mix_get_levels(&lv);
	CHECK_NEAR(lv.peak, 0.2, 1e-5);

	teardown();
}

static void test_cough_dip_ramps_and_release_returns_exactly(void)
{
	setup();
	master_mix_set_gain(1.0f);
	uint64_t ts = 6000000000ULL;
	struct master_mix_levels lv;

	/* Defaults: -20 dB dip level, 80 ms fade, no full mute, undipped. */
	float dip_db = 0.0f;
	bool dip_full = true;
	master_mix_get_dip_level(&dip_db, &dip_full);
	CHECK_NEAR(dip_db, MASTER_MIX_DIP_DEFAULT_DB, 1e-5);
	CHECK(!dip_full);
	CHECK_NEAR(master_mix_get_dip_fade_ms(),
		   MASTER_MIX_DIP_DEFAULT_FADE_MS, 1e-5);

	ts = feed_cycle_n(0.5f, ts, 256);
	master_mix_get_levels(&lv);
	CHECK_NEAR(lv.peak, 0.5, 1e-5);
	CHECK(!lv.dip_down);
	CHECK_NEAR(lv.dip_gain, 1.0, 1e-5);

	/* Hold the cough button: the first short block is lower but still
	 * audible; the 10 ms master ramp was already idle, so this is the dip
	 * fade (80 ms = 3840 samples, far longer than one 256-frame block).
	 * The transient hold does not bump the revision counter. */
	const unsigned hold_rev = master_mix_get_revision();
	master_mix_set_cough_held(true);
	CHECK(master_mix_get_cough_held());
	CHECK(master_mix_get_revision() == hold_rev);
	ts = feed_cycle_n(0.5f, ts, 256);
	master_mix_get_levels(&lv);
	CHECK(lv.dip_down);
	CHECK(!lv.dip_privacy);
	CHECK(lv.peak > 0.05f && lv.peak < 0.5f);
	CHECK(lv.dip_gain > 0.1f && lv.dip_gain < 1.0f);

	/* Full fade lands on the exact dip gain, not a cut. */
	for (int i = 0; i < 20; i++)
		ts = feed_cycle_n(0.5f, ts, 256);
	master_mix_get_levels(&lv);
	CHECK_NEAR(lv.peak, 0.05, 1e-5);
	CHECK(lv.dip_gain == 0.1f);

	/* Release mid-fade: no jump, and the ramp returns to exactly unity. */
	master_mix_set_cough_held(false);
	CHECK(!master_mix_get_cough_held());
	for (int i = 0; i < 4; i++)
		ts = feed_cycle_n(0.5f, ts, 256);
	master_mix_get_levels(&lv);
	CHECK(lv.peak > 0.05f && lv.peak < 0.5f);
	master_mix_set_cough_held(true); /* re-press mid fade-out */
	for (int i = 0; i < 20; i++)
		ts = feed_cycle_n(0.5f, ts, 256);
	master_mix_get_levels(&lv);
	CHECK_NEAR(lv.peak, 0.05, 1e-5);
	master_mix_set_cough_held(false);
	for (int i = 0; i < 20; i++)
		ts = feed_cycle_n(0.5f, ts, 256);
	master_mix_get_levels(&lv);
	CHECK_NEAR(lv.peak, 0.5, 1e-5);
	CHECK(!lv.dip_down);
	CHECK(lv.dip_gain == 1.0f);

	/* The master fader and the effect settings never moved. */
	CHECK_NEAR(master_mix_get_gain(), 1.0, 1e-6);
	CHECK(!master_mix_get_limiter());
	CHECK(!master_mix_get_compressor());
	teardown();
}

static void test_privacy_dip_latch_hotkeys_and_limiter(void)
{
	setup();
	master_mix_set_gain(0.8f);
	master_mix_set_limiter(true);
	master_mix_set_limiter_params(-1.0f, 100.0f);
	master_mix_set_compressor_params(-15.0f, 4.0f, 12.0f, 300.0f);
	uint64_t ts = 6100000000ULL;
	struct master_mix_levels lv;

	/* Privacy is latching and follows the hotkey through the revision. */
	const unsigned rev_before = master_mix_get_revision();
	master_mix_hotkey_toggle_privacy();
	CHECK(master_mix_get_privacy_latched());
	CHECK(master_mix_get_revision() != rev_before);
	for (int i = 0; i < 20; i++)
		ts = feed_cycle_n(0.5f, ts, 256);
	master_mix_get_levels(&lv);
	CHECK(lv.dip_down);
	CHECK(lv.dip_privacy);
	/* 0.5 * master 0.8 * dip 0.1 = 0.04. */
	CHECK_NEAR(lv.peak, 0.04, 1e-5);
	/* The fader, limiter and compressor settings are frozen. */
	CHECK_NEAR(master_mix_get_gain(), 0.8, 1e-6);
	float thresh = 0.0f, release = 0.0f;
	master_mix_get_limiter_params(&thresh, &release);
	CHECK_NEAR(thresh, -1.0, 1e-6);
	CHECK_NEAR(release, 100.0, 1e-6);
	float c_thresh = 0.0f, c_ratio = 0.0f, c_attack = 0.0f, c_release = 0.0f;
	master_mix_get_compressor_params(&c_thresh, &c_ratio, &c_attack,
					&c_release);
	CHECK_NEAR(c_thresh, -15.0, 1e-5);
	CHECK_NEAR(c_ratio, 4.0, 1e-5);
	CHECK_NEAR(c_attack, 12.0, 1e-5);
	CHECK_NEAR(c_release, 300.0, 1e-5);

	/* The limiter sees the dipped bus: 1.5 through a -20 dB dip is 0.15,
	 * below the -1 dBFS threshold, so it does not reduce. */
	master_mix_set_gain(1.0f);
	master_mix_set_compressor(false);
	ts = feed_cycle(1.5f, ts);
	master_mix_get_levels(&lv);
	CHECK_NEAR(lv.peak, 0.15, 1e-4);
	CHECK_NEAR(lv.limiter_reduction, 0.0, 1e-5);

	/* Toggling the latch off fades back up; the limiter then sees the hot
	 * undipped mix and holds it at its threshold. */
	master_mix_hotkey_toggle_privacy();
	CHECK(!master_mix_get_privacy_latched());
	for (int i = 0; i < 20; i++)
		ts = feed_cycle(1.5f, ts);
	master_mix_get_levels(&lv);
	CHECK(!lv.dip_down);
	CHECK(lv.dip_gain == 1.0f);
	CHECK(lv.peak >= 0.891f && lv.peak <= 0.892f);
	CHECK(lv.limiter_reduction > 0.0f);

	/* Cough is hold-only: releasing the hotkey ends the dip; a quick
	 * press/release during the fade settles back on unity. */
	master_mix_set_limiter(false);
	master_mix_set_cough_held(true);
	CHECK(master_mix_get_cough_held());
	ts = feed_cycle(0.3f, ts);
	master_mix_set_cough_held(false);
	CHECK(!master_mix_get_cough_held());
	for (int i = 0; i < 20; i++)
		ts = feed_cycle(0.3f, ts);
	master_mix_get_levels(&lv);
	CHECK(!lv.dip_down);
	CHECK_NEAR(lv.peak, 0.3, 1e-5);

	/* Rapid toggles without a block in between leave the last state. */
	for (int i = 0; i < 5; i++)
		master_mix_hotkey_toggle_privacy();
	CHECK(master_mix_get_privacy_latched());
	master_mix_hotkey_toggle_privacy();
	CHECK(!master_mix_get_privacy_latched());

	/* Saving while privacy is down still stores the untouched fader and
	 * no active dip flag. */
	master_mix_set_privacy_latched(true);
	master_mix_set_gain(0.8f);
	master_mix_save_settings();
	struct obs_data *saved = obs_stub_saved_data(kProfileDir);
	CHECK(saved != NULL);
	if (saved) {
		CHECK_NEAR(obs_data_get_double(saved, "gain"), 0.8, 1e-5);
		CHECK(!obs_data_get_bool(saved, "privacy_latched"));
		CHECK(!obs_data_get_bool(saved, "cough_held"));
	}
	teardown();
}

static void test_dip_settings_roundtrip_and_not_restored_active(void)
{
	setup();
	master_mix_set_dip_level(-40.0f, false);
	master_mix_set_dip_fade_ms(120.0f);
	master_mix_set_privacy_latched(true);
	master_mix_set_cough_held(true);
	master_mix_save_settings();

	master_mix_shutdown();
	master_mix_free_settings();
	CHECK(master_mix_init());
	/* A session that ended dipped starts undipped. */
	CHECK(!master_mix_get_privacy_latched());
	CHECK(!master_mix_get_cough_held());

	master_mix_load_settings();
	CHECK(!master_mix_get_privacy_latched());
	CHECK(!master_mix_get_cough_held());
	float dip_db = 0.0f;
	bool dip_full = true;
	master_mix_get_dip_level(&dip_db, &dip_full);
	CHECK_NEAR(dip_db, -40.0, 1e-5);
	CHECK(!dip_full);
	CHECK_NEAR(master_mix_get_dip_fade_ms(), 120.0, 1e-5);

	uint64_t ts = 6200000000ULL;
	struct master_mix_levels lv;
	ts = feed_cycle(0.5f, ts);
	master_mix_get_levels(&lv);
	CHECK(!lv.dip_down);
	CHECK_NEAR(lv.peak, 0.5, 1e-5);

	/* Bad or out-of-range profile values are clamped. */
	obs_data_t *bad = obs_data_create();
	obs_data_set_double(bad, "dip_level_db", 99.0);
	obs_data_set_double(bad, "dip_fade_ms", 9999.0);
	CHECK(obs_data_save_json_safe(bad,
				      "/stub-profile/master-audio-mix.json",
				      "tmp", "bak"));
	obs_data_release(bad);
	master_mix_load_settings();
	master_mix_get_dip_level(&dip_db, &dip_full);
	/* A positive level clamps to 0 dB, a too-long fade to 500 ms. */
	CHECK_NEAR(dip_db, MASTER_MIX_DIP_MAX_DB, 1e-5);
	CHECK_NEAR(master_mix_get_dip_fade_ms(),
		   MASTER_MIX_DIP_MAX_FADE_MS, 1e-5);

	/* Presets do not store the dip state in either direction. */
	master_mix_set_dip_level(-20.0f, true);
	master_mix_set_dip_fade_ms(80.0f);
	master_mix_set_privacy_latched(true);
	CHECK(master_mix_save_preset("Dip"));
	master_mix_set_privacy_latched(false);
	CHECK(master_mix_apply_preset(0));
	CHECK(!master_mix_get_privacy_latched());
	master_mix_set_privacy_latched(true);
	CHECK(master_mix_apply_preset(0));
	CHECK(master_mix_get_privacy_latched());
	teardown();
}

static void test_clipping_indicator_follows_bus_output(void)
{
	setup();
	master_mix_set_gain(1.0f);
	uint64_t ts = 5000000000ULL;
	struct master_mix_levels lv;

	/* Limiter and compressor off: the hot mix leaves the chain above
	 * 0 dBFS and is clamped - the indicator lights. */
	ts = feed_cycle(1.5f, ts);
	master_mix_get_levels(&lv);
	CHECK(lv.active);
	CHECK_NEAR(lv.pre_peak, 1.5, 1e-5);
	CHECK(lv.clipping);
	CHECK_NEAR(lv.peak, 1.0, 1e-6);
	CHECK_NEAR(lv.limiter_reduction, 0.0, 1e-6);
	CHECK_NEAR(lv.compressor_reduction, 0.0, 1e-6);

	/* Limiter on (default -1 dBFS): it holds the bus below full scale, so
	 * the indicator stays dark although the mix is over 0 dBFS. */
	master_mix_set_limiter(true);
	ts = feed_cycle(1.5f, ts);
	master_mix_get_levels(&lv);
	CHECK_NEAR(lv.pre_peak, 1.5, 1e-5);
	CHECK(!lv.clipping);
	/* The one-pole release lets the gain rise a hair between samples, so
	 * the held level sits just around the threshold - still far below
	 * full scale. */
	CHECK(lv.peak >= 0.891251f && lv.peak <= 0.892f);
	CHECK(lv.limiter_reduction > 0.0f);

	/* Limiter at 0 dBFS: the output reaches full scale but never exceeds
	 * it, so the indicator stays dark here too. */
	master_mix_set_limiter_params(0.0f, 100.0f);
	ts = feed_cycle(1.5f, ts);
	master_mix_get_levels(&lv);
	CHECK(!lv.clipping);
	CHECK_NEAR(lv.peak, 1.0, 1e-6);
	CHECK(lv.limiter_reduction > 0.0f);

	/* Compressor alone: after its attack the output is below 0 dBFS, so no
	 * clipping. The first block still contains the attack, so feed twice. */
	master_mix_set_limiter(false);
	master_mix_set_compressor(true);
	master_mix_set_compressor_params(-12.0f, 4.0f, 1.0f, 100.0f);
	ts = feed_cycle(1.5f, ts);
	ts = feed_cycle(1.5f, ts);
	master_mix_get_levels(&lv);
	CHECK(!lv.clipping);
	CHECK(lv.peak < 1.0f);
	CHECK(lv.compressor_reduction > 0.0f);

	/* A mix under 0 dBFS never lights the indicator. */
	master_mix_set_compressor(false);
	ts = feed_cycle(0.5f, ts);
	master_mix_get_levels(&lv);
	CHECK(!lv.clipping);
	CHECK_NEAR(lv.peak, 0.5, 1e-6);

	/* Limiter and compressor together still leave no clip. */
	master_mix_set_compressor(true);
	master_mix_set_compressor_params(-12.0f, 4.0f, 1.0f, 100.0f);
	master_mix_set_limiter(true);
	master_mix_set_limiter_params(-1.0f, 100.0f);
	ts = feed_cycle(1.5f, ts);
	ts = feed_cycle(1.5f, ts);
	master_mix_get_levels(&lv);
	CHECK(!lv.clipping);
	CHECK(lv.peak < 1.0f);

	teardown();
}

/* ---------------------------------------------------------------------- */
/* Bus recorder (WAV): start/stop, file content, errors, shutdown           */
/* ---------------------------------------------------------------------- */

static uint16_t rec_u16(const unsigned char *p)
{
	return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rec_u32(const unsigned char *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
	       ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static unsigned char *rec_read_file(const char *path, size_t *out_len)
{
	FILE *file = fopen(path, "rb");
	if (!file)
		return NULL;
	if (fseek(file, 0, SEEK_END) != 0) {
		fclose(file);
		return NULL;
	}
	const long length = ftell(file);
	if (length < 0 || fseek(file, 0, SEEK_SET) != 0) {
		fclose(file);
		return NULL;
	}
	unsigned char *data = malloc((size_t)length + 1);
	if (!data) {
		fclose(file);
		return NULL;
	}
	const size_t got = fread(data, 1, (size_t)length, file);
	fclose(file);
	if (got != (size_t)length) {
		free(data);
		return NULL;
	}
	*out_len = got;
	return data;
}

static bool rec_path_looks_valid(const char *path)
{
	const size_t length = strlen(path);
	return strstr(path, "rivulet-mix-bus-") != NULL &&
	       length > 4 && strcmp(path + length - 4, ".wav") == 0;
}

static void test_recorder_records_master_bus(void)
{
	setup();
	/* Monitor volume stays out of the recording: the bus (post limiter,
	 * pre monitor volume) is what the master meter sees. */
	master_mix_set_gain(1.0f);
	master_mix_set_monitor_gain(0.25f);
	master_mix_set_limiter(true);
	master_mix_set_limiter_params(-6.0f, 100.0f);
	master_mix_set_record_format(MASTER_MIX_RECORD_FORMAT_FLOAT32);
	master_mix_set_record_dir(".");

	CHECK(!master_mix_is_recording());
	CHECK(strcmp(master_mix_get_record_path(), "") == 0);
	CHECK(master_mix_record_start());
	CHECK(master_mix_is_recording());
	/* Starting again while running is a no-op, not a second file. */
	CHECK(master_mix_record_start());

	char float_path[1024];
	snprintf(float_path, sizeof(float_path), "%s",
		 master_mix_get_record_path());
	CHECK(rec_path_looks_valid(float_path));
	CHECK(status_is(MASTER_MIX_STATUS_INFO,
			MASTER_MIX_STATUS_MESSAGE_RECORDER_ACTIVE, float_path));

	/* Changing folder/format while recording does not touch the active
	 * file and does not crash; the new values apply to the next start. */
	master_mix_set_record_format(MASTER_MIX_RECORD_FORMAT_PCM16);
	master_mix_set_record_dir("missing-recorder-folder-xyz");
	CHECK(master_mix_is_recording());
	CHECK(status_is(MASTER_MIX_STATUS_INFO,
			MASTER_MIX_STATUS_MESSAGE_RECORDER_ACTIVE, float_path));

	uint64_t ts = 5000000000ULL;
	ts = feed_cycle(0.9f, ts);
	struct master_mix_levels lv;
	master_mix_get_levels(&lv);
	CHECK(lv.active);
	CHECK(lv.peak > 0.45f && lv.peak < 0.6f);

	master_mix_record_stop();
	CHECK(!master_mix_is_recording());
	CHECK(strcmp(master_mix_get_record_path(), "") == 0);
	struct master_mix_status status;
	CHECK(!master_mix_get_status(&status));

	/* Float32 WAV: header valid, expected length, samples match the
	 * post-limiter master meter (not the 0.25 monitor volume). */
	const uint32_t float_bytes = FEED_FRAMES * FEED_CHANNELS * 4u;
	size_t length = 0;
	unsigned char *data = rec_read_file(float_path, &length);
	CHECK(data != NULL);
	if (data) {
		CHECK(length == 56 + float_bytes);
		CHECK(memcmp(data, "RIFF", 4) == 0);
		CHECK(memcmp(data + 8, "WAVE", 4) == 0);
		CHECK(rec_u16(data + 20) == 3);
		CHECK(rec_u16(data + 22) == FEED_CHANNELS);
		CHECK(rec_u32(data + 24) == 48000);
		CHECK(rec_u16(data + 34) == 32);
		CHECK(rec_u32(data + 44) == FEED_FRAMES);
		CHECK(rec_u32(data + 52) == float_bytes);
		float max_sample = 0.0f;
		for (uint32_t i = 0; i < FEED_FRAMES * FEED_CHANNELS; i++) {
			float sample = 0.0f;
			memcpy(&sample, data + 56 + (size_t)i * 4,
			       sizeof(sample));
			if (fabsf(sample) > max_sample)
				max_sample = fabsf(sample);
		}
		CHECK_NEAR(max_sample, lv.peak, 1e-4);
		free(data);
	}
	remove(float_path);

	/* Second recording, PCM16, no limiter: format choice applies to new
	 * recordings and the sample conversion is correct. */
	master_mix_set_limiter(false);
	master_mix_set_record_dir(".");
	master_mix_set_record_format(MASTER_MIX_RECORD_FORMAT_PCM16);
	CHECK(master_mix_record_start());
	char pcm_path[1024];
	snprintf(pcm_path, sizeof(pcm_path), "%s",
		 master_mix_get_record_path());
	CHECK(rec_path_looks_valid(pcm_path));
	ts = feed_cycle(0.5f, ts);
	master_mix_record_stop();

	const uint32_t pcm_bytes = FEED_FRAMES * FEED_CHANNELS * 2u;
	length = 0;
	data = rec_read_file(pcm_path, &length);
	CHECK(data != NULL);
	if (data) {
		CHECK(length == 44 + pcm_bytes);
		CHECK(rec_u16(data + 20) == 1);
		CHECK(rec_u16(data + 22) == FEED_CHANNELS);
		CHECK(rec_u16(data + 34) == 16);
		CHECK(rec_u32(data + 40) == pcm_bytes);
		CHECK((int16_t)rec_u16(data + 44) == 16384);
		free(data);
	}
	remove(pcm_path);
	teardown();
}

static void test_recorder_missing_folder_keeps_audio_running(void)
{
	setup();
	master_mix_set_record_dir("missing-recorder-folder-xyz");
	CHECK(!master_mix_is_recording());
	CHECK(!master_mix_record_start());
	CHECK(!master_mix_is_recording());
	CHECK(status_is(MASTER_MIX_STATUS_ERROR,
			MASTER_MIX_STATUS_MESSAGE_RECORDER_FOLDER_MISSING,
			"missing-recorder-folder-xyz"));

	/* The audio path is independent of the failed recording. */
	uint64_t ts = 5000000000ULL;
	ts = feed_cycle(0.4f, ts);
	struct master_mix_levels lv;
	master_mix_get_levels(&lv);
	CHECK(lv.active);
	CHECK_NEAR(lv.peak, 0.4, 1e-5);

	/* No folder configured at all reports the same error. */
	master_mix_set_record_dir("");
	CHECK(!master_mix_record_start());
	CHECK(status_is(MASTER_MIX_STATUS_ERROR,
			MASTER_MIX_STATUS_MESSAGE_RECORDER_FOLDER_MISSING, ""));

	/* Picking an existing folder recovers without a restart. */
	master_mix_set_record_dir(".");
	CHECK(master_mix_record_start());
	CHECK(master_mix_is_recording());
	char path[1024];
	snprintf(path, sizeof(path), "%s", master_mix_get_record_path());
	CHECK(rec_path_looks_valid(path));
	CHECK(status_is(MASTER_MIX_STATUS_INFO,
			MASTER_MIX_STATUS_MESSAGE_RECORDER_ACTIVE, path));
	master_mix_record_stop();
	remove(path);
	struct master_mix_status final_status;
	CHECK(!master_mix_get_status(&final_status));
	teardown();
}

static void test_recorder_shutdown_finalizes_file(void)
{
	setup();
	master_mix_set_record_dir(".");
	CHECK(master_mix_record_start());
	char path[1024];
	snprintf(path, sizeof(path), "%s", master_mix_get_record_path());
	CHECK(rec_path_looks_valid(path));

	const uint64_t ts = 5000000000ULL;
	(void)feed_cycle(0.25f, ts);

	/* Shutdown while recording (no manual stop): the plugin must stop the
	 * writer, drain the ring and write a valid, complete WAV header. */
	master_mix_shutdown();
	CHECK(!master_mix_is_recording());

	const uint32_t data_bytes = FEED_FRAMES * FEED_CHANNELS * 4u;
	size_t length = 0;
	unsigned char *data = rec_read_file(path, &length);
	CHECK(data != NULL);
	if (data) {
		CHECK(length == 56 + data_bytes);
		CHECK(memcmp(data, "RIFF", 4) == 0);
		CHECK(memcmp(data + 8, "WAVE", 4) == 0);
		CHECK(rec_u32(data + 4) == (uint32_t)(48 + data_bytes));
		CHECK(rec_u32(data + 52) == data_bytes);
		CHECK(rec_u32(data + 44) == FEED_FRAMES);
		free(data);
	}
	remove(path);
	teardown();
}

static void test_recorder_settings_defaults_and_clamp(void)
{
	setup();
	CHECK(strcmp(master_mix_get_record_dir(), "") == 0);
	CHECK(master_mix_get_record_format() ==
	      MASTER_MIX_RECORD_FORMAT_FLOAT32);

	master_mix_set_record_dir("/tmp/rivulet-recordings");
	CHECK(strcmp(master_mix_get_record_dir(), "/tmp/rivulet-recordings") ==
	      0);
	master_mix_set_record_dir(NULL);
	CHECK(strcmp(master_mix_get_record_dir(), "") == 0);

	master_mix_set_record_format(99);
	CHECK(master_mix_get_record_format() == MASTER_MIX_RECORD_FORMAT_PCM16);
	master_mix_set_record_format(-5);
	CHECK(master_mix_get_record_format() ==
	      MASTER_MIX_RECORD_FORMAT_FLOAT32);
	master_mix_set_record_format(MASTER_MIX_RECORD_FORMAT_PCM24);
	CHECK(master_mix_get_record_format() == MASTER_MIX_RECORD_FORMAT_PCM24);

	/* A failed start leaves no active recorder behind. */
	master_mix_set_record_dir("missing-recorder-folder-xyz");
	CHECK(!master_mix_record_start());
	CHECK(!master_mix_is_recording());
	teardown();
}

static void test_old_profile_without_eq_loads_flat(void)
{
	setup();
	master_mix_set_eq(true);
	master_mix_set_eq_band(0, true, 150.0f, 6.0f, 0.5f);
	master_mix_set_eq_band(2, true, 2000.0f, -6.0f, 3.0f);

	/* A profile written before the EQ existed: none of the eq_* keys. */
	obs_data_t *old = obs_data_create();
	obs_data_set_double(old, "gain", 0.7);
	obs_data_set_double(old, "monitor_gain", 0.9);
	obs_data_set_bool(old, "muted", false);
	CHECK(obs_data_save_json_safe(old,
				      "/stub-profile/master-audio-mix.json",
				      "tmp", "bak"));
	obs_data_release(old);

	master_mix_load_settings();
	CHECK(!master_mix_get_eq());
	CHECK_NEAR(master_mix_get_gain(), 0.7, 1e-4);
	CHECK_NEAR(master_mix_get_monitor_gain(), 0.9, 1e-4);
	for (int i = 0; i < MASTER_MIX_EQ_BANDS; i++) {
		const struct master_mix_eq_band_params def =
			master_mix_eq_band_default(i);
		bool band_on = false;
		float freq = 0.0f, gain = 0.0f, q = 0.0f;
		master_mix_get_eq_band(i, &band_on, &freq, &gain, &q);
		CHECK(band_on == def.enabled);
		CHECK_NEAR(freq, def.frequency_hz, 1e-4);
		CHECK_NEAR(gain, def.gain_db, 1e-6);
		CHECK_NEAR(q, def.q, 1e-5);
	}
	teardown();
}

static void test_eq_affects_master_bus(void)
{
	setup();
	uint64_t ts = 6000000000ULL;
	struct master_mix_levels lv;

	master_mix_set_gain(1.0f);
	/* EQ on, all bands flat: the bus is unchanged. */
	master_mix_set_eq(true);
	ts = feed_cycle(0.1f, ts);
	master_mix_get_levels(&lv);
	CHECK_NEAR(lv.peak, 0.1, 1e-6);

	/* Low shelf +6 dB at 200 Hz boosts DC by the full +6 dB. */
	master_mix_set_eq_band(0, true, 200.0f, 6.0f,
			       MASTER_MIX_EQ_DEFAULT_SLOPE);
	for (int i = 0; i < 8; i++)
		ts = feed_cycle(0.1f, ts);
	master_mix_get_levels(&lv);
	CHECK_NEAR(lv.peak, 0.1 * pow(10.0, 6.0 / 20.0), 0.01);

	/* EQ off: back at the input level. */
	master_mix_set_eq(false);
	for (int i = 0; i < 4; i++)
		ts = feed_cycle(0.1f, ts);
	master_mix_get_levels(&lv);
	CHECK_NEAR(lv.peak, 0.1, 1e-4);
	teardown();
}

int main(void)
{
	test_preset_apply_and_cursor();
	test_trim_recall_on_preset_apply();
	test_monitor_send_lifecycle_and_retry();
	test_loop_detection_with_monitor_outputs();
	test_settings_roundtrip_new_fields();
	test_old_profile_without_eq_loads_flat();
	test_eq_affects_master_bus();
	test_clipping_indicator_follows_bus_output();
	test_gain_ramps_are_click_free();
	test_cough_dip_ramps_and_release_returns_exactly();
	test_privacy_dip_latch_hotkeys_and_limiter();
	test_dip_settings_roundtrip_and_not_restored_active();
	test_recorder_records_master_bus();
	test_recorder_missing_folder_keeps_audio_running();
	test_recorder_shutdown_finalizes_file();
	test_recorder_settings_defaults_and_clamp();

	if (g_failures) {
		fprintf(stderr, "%d of %d checks failed\n", g_failures,
			g_checks);
		return 1;
	}
	printf("integration: %d checks passed\n", g_checks);
	return 0;
}
