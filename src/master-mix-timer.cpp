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

#include <QObject>
#include <QTimer>

#include "master-mix-timer.h"
#include "master-mix.h"

namespace {

/* 250 ms. The shortest wait before a retry is one second (see
 * master-mix-device.h), so a tick four times per second costs three cheap
 * comparisons per second and still fires a due retry within a frame of it
 * becoming due. Throttling the work itself is the core's job - this is only
 * how often it is asked. */
constexpr int kDeviceTickMs = 250;

/* Owned by the module, not by a parent object: the timer has to exist even
 * when the dock was never created (the frontend may be absent in a headless
 * run) and it must outlive the dock, which is destroyed on exit. */
QTimer *g_device_timer = nullptr;

} // namespace

void master_mix_start_device_timer(void)
{
	if (g_device_timer)
		return;

	QTimer *timer = new QTimer();
	/* A coarse timer may fire up to 5 % late, which is nothing against the
	 * one-second minimum between two retries, and it does not keep the
	 * event loop from going idle. */
	timer->setTimerType(Qt::CoarseTimer);
	timer->setInterval(kDeviceTickMs);

	QObject::connect(timer, &QTimer::timeout, timer,
			 []() { master_mix_device_tick(); });

	timer->start();
	g_device_timer = timer;
}

void master_mix_stop_device_timer(void)
{
	if (!g_device_timer)
		return;

	g_device_timer->stop();
	delete g_device_timer;
	g_device_timer = nullptr;
}
