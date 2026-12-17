/*
 * Unit tests for the output device selection policy (src/master-mix-device.c)
 *
 * The case that matters is the one a profile hits after a device was unplugged:
 * its id is missing from a usable device list, and the selection must *not* be
 * dropped - it waits until the device is back. No OBS dependency here, the
 * enumeration result is passed in.
 *
 * Copyright (C) 2026 Steffen Brumm
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#include <stdio.h>
#include <stdlib.h>

#include "master-mix-device.h"

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond)                                                          \
	do {                                                                 \
		g_checks++;                                                  \
		if (!(cond)) {                                               \
			g_failures++;                                        \
			fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__,        \
				__LINE__, #cond);                            \
		}                                                            \
	} while (0)

/* The id from the report, and a device that is part of the list. */
static const char *const missing_id =
	"{0.0.0.00000000}.{d7be964b-7e88-4557-8ad4-10c10c19fa1a}";
static const char *const present_id =
	"{0.0.0.00000000}.{0b11eff9-bf02-4380-b288-242454823d77}";

/* ---------------------------------------------------------------------- */

static void test_no_selection(void)
{
	CHECK(master_mix_device_load_action(NULL, true, false) ==
	      MASTER_MIX_DEVICE_LOAD_NONE);
	CHECK(master_mix_device_load_action("", true, false) ==
	      MASTER_MIX_DEVICE_LOAD_NONE);
	/* An empty selection is off, whatever the device list says. */
	CHECK(master_mix_device_load_action("", false, true) ==
	      MASTER_MIX_DEVICE_LOAD_NONE);
}

static void test_default_always_opens(void)
{
	CHECK(master_mix_device_load_action("default", true, false) ==
	      MASTER_MIX_DEVICE_LOAD_OPEN);
	CHECK(master_mix_device_load_action("default", true, true) ==
	      MASTER_MIX_DEVICE_LOAD_OPEN);
	CHECK(master_mix_device_load_action("default", false, false) ==
	      MASTER_MIX_DEVICE_LOAD_OPEN);
}

static void test_present_device_opens(void)
{
	CHECK(master_mix_device_load_action(present_id, true, true) ==
	      MASTER_MIX_DEVICE_LOAD_OPEN);
	/* Found even without a trustworthy list: it is there. */
	CHECK(master_mix_device_load_action(present_id, false, true) ==
	      MASTER_MIX_DEVICE_LOAD_OPEN);
}

static void test_missing_device_keeps_the_selection(void)
{
	/* The reported case: the id is not in a usable list any more. */
	CHECK(master_mix_device_load_action(missing_id, true, false) ==
	      MASTER_MIX_DEVICE_LOAD_WAIT);
}

static void test_unknown_list_opens(void)
{
	/* No list at all (audio server not up yet): trying is the only way to
	 * find out, and waiting here could keep a valid selection silent. */
	CHECK(master_mix_device_load_action(missing_id, false, false) ==
	      MASTER_MIX_DEVICE_LOAD_OPEN);
}

static void test_retry_interval(void)
{
	const uint64_t interval = MASTER_MIX_DEVICE_RETRY_INTERVAL_NS;

	/* Never checked: due right away. */
	CHECK(master_mix_device_retry_due(0, 0, interval));
	CHECK(master_mix_device_retry_due(5000, 0, interval));

	/* Too early, exactly on time, late. */
	CHECK(!master_mix_device_retry_due(interval - 1, 0 + 1, interval));
	CHECK(!master_mix_device_retry_due(interval / 2, 1, interval));
	CHECK(master_mix_device_retry_due(1 + interval, 1, interval));
	CHECK(master_mix_device_retry_due(1 + interval * 10, 1, interval));

	/* The interval belongs to the caller: a failed open backs off. */
	CHECK(!master_mix_device_retry_due(interval, 1, interval * 2));
	CHECK(master_mix_device_retry_due(1 + interval * 2, 1, interval * 2));

	/* A clock that moved backwards must not postpone the check forever. */
	CHECK(master_mix_device_retry_due(10, 100, interval));
}

static void test_open_retry_delay(void)
{
	const uint64_t first = master_mix_device_open_retry_delay_ns(0);

	/* The first retry comes quickly - a device that was just released
	 * should not stay silent for long. */
	CHECK(first >= 1000000000ULL);
	CHECK(first <= 2000000000ULL);

	/* It grows with every failure ... */
	CHECK(master_mix_device_open_retry_delay_ns(1) > first);
	CHECK(master_mix_device_open_retry_delay_ns(3) >
	      master_mix_device_open_retry_delay_ns(2));

	/* ... and stops at the cap instead of growing without bound, so a
	 * device that never opens cannot occupy the UI thread every second. */
	const uint64_t cap = MASTER_MIX_DEVICE_OPEN_RETRY_MAX_NS;
	CHECK(master_mix_device_open_retry_delay_ns(4) <= cap);
	CHECK(master_mix_device_open_retry_delay_ns(1000) == cap);
	CHECK(master_mix_device_open_retry_delay_ns(4294967295u) == cap);
}

static void test_same_device(void)
{
	/* Two ids of the same device. */
	CHECK(master_mix_device_same(present_id, present_id, NULL));
	CHECK(!master_mix_device_same(present_id, missing_id, NULL));

	/* "default" against "default" is the state a fresh profile starts in.
	 * It is the same output whether the endpoint could be resolved or not. */
	CHECK(master_mix_device_same("default", "default", NULL));
	CHECK(master_mix_device_same("default", "default", present_id));

	/* A concrete id next to "default" is the same output only when it is the
	 * resolved default endpoint - the case the loop warning is for. */
	CHECK(master_mix_device_same(present_id, "default", present_id));
	CHECK(master_mix_device_same("default", present_id, present_id));
	CHECK(!master_mix_device_same(present_id, "default", missing_id));
	CHECK(!master_mix_device_same("default", present_id, missing_id));

	/* Without a resolved default nothing can be concluded. */
	CHECK(!master_mix_device_same(present_id, "default", NULL));
	CHECK(!master_mix_device_same("default", present_id, NULL));
	CHECK(!master_mix_device_same(present_id, "default", ""));

	/* An empty side is "no device", not a match. */
	CHECK(!master_mix_device_same(NULL, present_id, present_id));
	CHECK(!master_mix_device_same("", present_id, present_id));
	CHECK(!master_mix_device_same(present_id, NULL, present_id));

	/* The keyword is matched without case; the ids are not. */
	CHECK(master_mix_device_same("Default", "default", NULL));
	CHECK(master_mix_device_same(present_id, "DEFAULT", present_id));
}

static void test_default_keyword(void)
{
	CHECK(master_mix_device_is_default("default"));
	CHECK(master_mix_device_is_default("Default"));
	CHECK(master_mix_device_is_default("DEFAULT"));
	CHECK(!master_mix_device_is_default(NULL));
	CHECK(!master_mix_device_is_default(""));
	CHECK(!master_mix_device_is_default(present_id));
	CHECK(!master_mix_device_is_default("default sink"));
}

static void test_loop_should_log(void)
{
	bool logged = false;

	/* No loop: nothing to log, state stays clear. */
	CHECK(!master_mix_device_loop_should_log(false, &logged));
	CHECK(!logged);

	/* The first check that finds the loop logs it, once. */
	CHECK(master_mix_device_loop_should_log(true, &logged));
	CHECK(logged);
	CHECK(!master_mix_device_loop_should_log(true, &logged));
	CHECK(!master_mix_device_loop_should_log(true, &logged));

	/* The loop ends, and the next appearance is news again. */
	CHECK(!master_mix_device_loop_should_log(false, &logged));
	CHECK(!logged);
	CHECK(master_mix_device_loop_should_log(true, &logged));

	/* A missing state pointer never claims a new appearance. */
	CHECK(!master_mix_device_loop_should_log(true, NULL));
	CHECK(!master_mix_device_loop_should_log(false, NULL));
}

static void test_loop_paths(void)
{
	const unsigned both = MASTER_MIX_LOOP_PATH_MONITORING |
			      MASTER_MIX_LOOP_PATH_OUTPUT;

	/* A source without a device captures nothing. */
	CHECK(master_mix_device_loop_paths(NULL, present_id, present_id,
					   present_id) == 0);
	CHECK(master_mix_device_loop_paths("", present_id, present_id,
					   present_id) == 0);

	/* Both paths off, or a source on another device: no loop. */
	CHECK(master_mix_device_loop_paths(present_id, NULL, NULL,
					   present_id) == 0);
	CHECK(master_mix_device_loop_paths(present_id, "", "",
					   present_id) == 0);
	CHECK(master_mix_device_loop_paths(missing_id, present_id, "",
					   present_id) == 0);

	/* Monitoring only, output device only, and both on the same device. */
	CHECK(master_mix_device_loop_paths(present_id, present_id, "", NULL) ==
	      MASTER_MIX_LOOP_PATH_MONITORING);
	CHECK(master_mix_device_loop_paths(present_id, "", present_id, NULL) ==
	      MASTER_MIX_LOOP_PATH_OUTPUT);
	CHECK(master_mix_device_loop_paths(present_id, present_id, present_id,
					   NULL) == both);

	/* One side "default": the source and the playback path are the same
	 * output when the named device is the resolved default endpoint. */
	CHECK(master_mix_device_loop_paths("default", present_id, "",
					   present_id) ==
	      MASTER_MIX_LOOP_PATH_MONITORING);
	CHECK(master_mix_device_loop_paths(present_id, "default", "",
					   present_id) ==
	      MASTER_MIX_LOOP_PATH_MONITORING);
	CHECK(master_mix_device_loop_paths("default", present_id, "",
					   missing_id) == 0);
	CHECK(master_mix_device_loop_paths("default", "default", "",
					   NULL) ==
	      MASTER_MIX_LOOP_PATH_MONITORING);
}

static void test_loop_actions(void)
{
	const unsigned both_paths = MASTER_MIX_LOOP_PATH_MONITORING |
				    MASTER_MIX_LOOP_PATH_OUTPUT;
	const unsigned expected =
		MASTER_MIX_LOOP_ACTION_DISABLE_MONITORING |
		MASTER_MIX_LOOP_ACTION_CHANGE_MONITORING_DEVICE;

	/* No loop, or a loop through the direct output only: the dock's Output
	 * Device combo is the fix there, so no monitoring action is offered. */
	CHECK(master_mix_device_loop_actions(MASTER_MIX_LOOP_PATH_NONE) ==
	      MASTER_MIX_LOOP_ACTION_NONE);
	CHECK(master_mix_device_loop_actions(MASTER_MIX_LOOP_PATH_OUTPUT) ==
	      MASTER_MIX_LOOP_ACTION_NONE);

	/* Monitoring closes the loop: turning it off and opening the settings
	 * are both offered, with or without the output path. */
	CHECK(master_mix_device_loop_actions(MASTER_MIX_LOOP_PATH_MONITORING) ==
	      expected);
	CHECK(master_mix_device_loop_actions(both_paths) == expected);

	/* Unknown bits alone are not a monitoring loop. */
	CHECK(master_mix_device_loop_actions(1u << 10) ==
	      MASTER_MIX_LOOP_ACTION_NONE);
}

/* ---------------------------------------------------------------------- */

int main(void)
{
	test_no_selection();
	test_default_always_opens();
	test_present_device_opens();
	test_missing_device_keeps_the_selection();
	test_unknown_list_opens();
	test_same_device();
	test_default_keyword();
	test_loop_paths();
	test_loop_should_log();
	test_loop_actions();
	test_retry_interval();
	test_open_retry_delay();

	printf("%d checks, %d failures\n", g_checks, g_failures);
	return g_failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
