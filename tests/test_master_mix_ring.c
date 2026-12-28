/*
 * Unit tests for the recorder's single-producer/single-consumer ring buffer
 * (src/master-mix-ring.c)
 *
 * Pure data, no OBS dependency - run with CTest.
 *
 * Copyright (C) 2026 Steffen Brumm
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <pthread.h>
#include <sched.h>
#endif

#if defined(_MSC_VER)
#include <intrin.h>
#endif

#include "master-mix-ring.h"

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
			fprintf(stderr,                                      \
				"FAIL %s:%d: |%g - %g| > %g\n", __FILE__,    \
				__LINE__, _a, _b, (double)(eps));            \
		}                                                            \
	} while (0)

static void test_init_validation(void)
{
	struct master_mix_ring ring;
	float plane[2] = {0.0f, 0.0f};
	const float *planes[1] = {plane};

	CHECK(!master_mix_ring_init(NULL, 2, 8));
	CHECK(!master_mix_ring_init(&ring, 0, 8));
	CHECK(!master_mix_ring_init(&ring, MASTER_MIX_RING_MAX_CHANNELS + 1, 8));
	CHECK(!master_mix_ring_init(&ring, 2, 0));
	CHECK(!master_mix_ring_init(&ring, 2, 1));
	CHECK(!master_mix_ring_init(&ring, 2, 6));
	CHECK(!master_mix_ring_init(&ring, 2, 3));
	CHECK(ring.samples == NULL);

	CHECK(master_mix_ring_init(&ring, 1, 2));
	CHECK(ring.samples != NULL);
	CHECK(master_mix_ring_available(&ring) == 0);
	CHECK(master_mix_ring_read(&ring, NULL, 1) == 0);
	CHECK(master_mix_ring_push_planar(&ring, NULL, 1) == 0);
	CHECK(master_mix_ring_push_planar(&ring, planes, 0) == 0);
	CHECK(master_mix_ring_read(&ring, plane, 0) == 0);
	CHECK(master_mix_ring_dropped_frames(&ring) == 0);
	master_mix_ring_free(&ring);
	master_mix_ring_free(&ring);
	master_mix_ring_free(NULL);

	CHECK(master_mix_ring_available(NULL) == 0);
	CHECK(master_mix_ring_dropped_frames(NULL) == 0);
	CHECK(master_mix_ring_push_planar(NULL, planes, 1) == 0);
	CHECK(master_mix_ring_read(NULL, plane, 1) == 0);
}

static void test_stereo_interleaving_and_blocks(void)
{
	struct master_mix_ring ring;
	CHECK(master_mix_ring_init(&ring, 2, 8));

	const float left[3] = {0.125f, 0.25f, 0.375f};
	const float right[3] = {-0.125f, -0.25f, -0.375f};
	const float *planes[2] = {left, right};

	/* A short block. */
	CHECK(master_mix_ring_push_planar(&ring, planes, 3) == 3);
	CHECK(master_mix_ring_available(&ring) == 3);

	/* A longer block with both channels, read in two pieces. */
	float big_left[5] = {1.0f, 2.0f, 3.0f, 4.0f, 5.0f};
	float big_right[5] = {-1.0f, -2.0f, -3.0f, -4.0f, -5.0f};
	const float *big_planes[2] = {big_left, big_right};
	CHECK(master_mix_ring_push_planar(&ring, big_planes, 5) == 5);
	CHECK(master_mix_ring_available(&ring) == 8);

	float out[16];
	CHECK(master_mix_ring_read(&ring, out, 2) == 2);
	CHECK_NEAR(out[0], 0.125, 1e-6);
	CHECK_NEAR(out[1], -0.125, 1e-6);
	CHECK_NEAR(out[2], 0.25, 1e-6);
	CHECK_NEAR(out[3], -0.25, 1e-6);

	/* Read eight frames into an oversized buffer: only the available
	 * six come back, in order. */
	CHECK(master_mix_ring_read(&ring, out, 8) == 6);
	CHECK_NEAR(out[0], 0.375, 1e-6);
	CHECK_NEAR(out[1], -0.375, 1e-6);
	CHECK_NEAR(out[2], 1.0, 1e-6);
	CHECK_NEAR(out[3], -1.0, 1e-6);
	CHECK_NEAR(out[10], 5.0, 1e-6);
	CHECK_NEAR(out[11], -5.0, 1e-6);
	CHECK(master_mix_ring_available(&ring) == 0);
	CHECK(master_mix_ring_read(&ring, out, 8) == 0);
	CHECK(master_mix_ring_dropped_frames(&ring) == 0);

	master_mix_ring_free(&ring);
}

static void test_overflow_drops_and_counts(void)
{
	struct master_mix_ring ring;
	CHECK(master_mix_ring_init(&ring, 1, 4));

	float block[10];
	for (int i = 0; i < 10; i++)
		block[i] = (float)i;
	const float *block_planes[1] = {block};

	/* A block larger than the whole ring: the first four frames fit, the
	 * rest is dropped instead of blocking or overwriting unread data. */
	CHECK(master_mix_ring_push_planar(&ring, block_planes, 10) == 4);
	CHECK(master_mix_ring_available(&ring) == 4);
	CHECK(master_mix_ring_dropped_frames(&ring) == 6);

	/* Full: another push accepts nothing and counts the drop. */
	CHECK(master_mix_ring_push_planar(&ring, block_planes, 3) == 0);
	CHECK(master_mix_ring_dropped_frames(&ring) == 9);

	float out[10];
	CHECK(master_mix_ring_read(&ring, out, 10) == 4);
	for (int i = 0; i < 4; i++)
		CHECK_NEAR(out[i], (double)i, 1e-6);
	CHECK(master_mix_ring_available(&ring) == 0);

	/* Space again: a partial push takes what fits and counts the rest. */
	CHECK(master_mix_ring_push_planar(&ring, block_planes, 7) == 4);
	CHECK(master_mix_ring_dropped_frames(&ring) == 12);
	CHECK(master_mix_ring_read(&ring, out, 4) == 4);
	CHECK_NEAR(out[3], 3.0, 1e-6);

	master_mix_ring_free(&ring);
}

static void test_wraparound_many_small_blocks(void)
{
	struct master_mix_ring ring;
	CHECK(master_mix_ring_init(&ring, 1, 4));

	float out[4];
	for (int i = 0; i < 20; i++) {
		float in[3];
		for (int j = 0; j < 3; j++)
			in[j] = (float)(i * 3 + j);
		const float *planes[1] = {in};
		CHECK(master_mix_ring_push_planar(&ring, planes, 3) == 3);
		CHECK(master_mix_ring_read(&ring, out, 3) == 3);
		for (int j = 0; j < 3; j++)
			CHECK_NEAR(out[j], (double)(i * 3 + j), 1e-6);
	}
	CHECK(master_mix_ring_available(&ring) == 0);
	CHECK(master_mix_ring_dropped_frames(&ring) == 0);
	master_mix_ring_free(&ring);
}

static void test_missing_plane_is_silence(void)
{
	struct master_mix_ring ring;
	CHECK(master_mix_ring_init(&ring, 2, 4));

	const float left[2] = {0.5f, 0.75f};
	const float *planes[2] = {left, NULL};
	CHECK(master_mix_ring_push_planar(&ring, planes, 2) == 2);

	float out[4] = {9.0f, 9.0f, 9.0f, 9.0f};
	CHECK(master_mix_ring_read(&ring, out, 2) == 2);
	CHECK_NEAR(out[0], 0.5, 1e-6);
	CHECK_NEAR(out[1], 0.0, 1e-6);
	CHECK_NEAR(out[2], 0.75, 1e-6);
	CHECK_NEAR(out[3], 0.0, 1e-6);

	master_mix_ring_free(&ring);
}

static void push_frames(struct master_mix_ring *ring, size_t first,
			size_t count)
{
	float left[8];
	float right[8];
	for (size_t i = 0; i < count; i++) {
		left[i] = (float)(first + i);
		right[i] = -(float)(first + i);
	}
	const float *planes[2] = {left, right};
	CHECK(master_mix_ring_push_planar(ring, planes, count) == count);
}

static void expect_frames(const float *out, size_t first, size_t count)
{
	for (size_t i = 0; i < count; i++) {
		CHECK_NEAR(out[i * 2], (double)(first + i), 1e-6);
		CHECK_NEAR(out[i * 2 + 1], -(double)(first + i), 1e-6);
	}
}

static void test_partial_blocks_and_partial_reads(void)
{
	struct master_mix_ring ring;
	CHECK(master_mix_ring_init(&ring, 2, 8));
	float out[32];

	/* A read larger than the ring returns only the available frames. */
	push_frames(&ring, 0, 3);
	CHECK(master_mix_ring_read(&ring, out, 5) == 3);
	expect_frames(out, 0, 3);
	CHECK(master_mix_ring_available(&ring) == 0);

	/* A partial read leaves the rest in order, across further pushes. */
	push_frames(&ring, 3, 2);
	CHECK(master_mix_ring_read(&ring, out, 1) == 1);
	expect_frames(out, 3, 1);
	push_frames(&ring, 5, 3);
	CHECK(master_mix_ring_read(&ring, out, 4) == 4);
	expect_frames(out, 4, 4);
	CHECK(master_mix_ring_available(&ring) == 0);

	/* Partial blocks across a wraparound keep the order too. */
	push_frames(&ring, 8, 5);
	CHECK(master_mix_ring_read(&ring, out, 2) == 2);
	expect_frames(out, 8, 2);
	push_frames(&ring, 13, 4);
	CHECK(master_mix_ring_read(&ring, out, 10) == 7);
	expect_frames(out, 10, 7);
	CHECK(master_mix_ring_available(&ring) == 0);
	CHECK(master_mix_ring_dropped_frames(&ring) == 0);

	master_mix_ring_free(&ring);
}

/* Concurrent producer/consumer stress test: the consumer checks that every
 * frame arrives intact and in order, that wraps and drops only skip frames
 * (never duplicate or corrupt them), and that the counters add up. Runs in
 * the TSAN test job to catch data races in the ring. */
struct ring_stress {
	struct master_mix_ring *ring;
	size_t total;
	volatile long long producer_done;
	size_t received;
	int failures;
};

static long long stress_load(const volatile long long *value)
{
#if defined(_MSC_VER)
	return (long long)_InterlockedCompareExchange64(
		(volatile __int64 *)value, 0, 0);
#else
	return __atomic_load_n(value, __ATOMIC_ACQUIRE);
#endif
}

static void stress_store(volatile long long *value, long long next)
{
#if defined(_MSC_VER)
	_InterlockedExchange64((volatile __int64 *)value, (__int64)next);
#else
	__atomic_store_n(value, next, __ATOMIC_RELEASE);
#endif
}

static void stress_yield(void)
{
#if defined(_WIN32)
	SwitchToThread();
#else
	sched_yield();
#endif
}

static void ring_stress_producer(struct ring_stress *state)
{
	const size_t total = state->total;
	size_t done = 0;
	unsigned iteration = 0;
	while (done < total) {
		size_t count = 1 + (iteration % 127);
		if (count > total - done)
			count = total - done;
		float left[127];
		float right[127];
		for (size_t i = 0; i < count; i++) {
			left[i] = (float)(done + i);
			right[i] = -(float)(done + i);
		}
		const float *planes[2] = {left, right};
		(void)master_mix_ring_push_planar(state->ring, planes, count);
		done += count;
		iteration++;
		if ((iteration & 7u) == 0)
			stress_yield();
	}
	stress_store(&state->producer_done, 1);
}

static void ring_stress_consumer(struct ring_stress *state)
{
	float out[2 * 113];
	long long previous = -1;
	unsigned iteration = 0;
	for (;;) {
		if (stress_load(&state->producer_done) != 0 &&
		    master_mix_ring_available(state->ring) == 0)
			break;
		const size_t want = 1 + (iteration % 113);
		const size_t got =
			master_mix_ring_read(state->ring, out, want);
		iteration++;
		if (got == 0) {
			stress_yield();
			continue;
		}
		for (size_t i = 0; i < got; i++) {
			const float left = out[i * 2];
			const float right = out[i * 2 + 1];
			const long long index = (long long)left;
			if (index < 0 || (size_t)index >= state->total ||
			    (float)index != left ||
			    fabsf(right + left) > 1e-6f || index <= previous)
				state->failures++;
			previous = index;
			state->received++;
		}
	}
}

#if defined(_WIN32)
static DWORD WINAPI ring_stress_producer_entry(LPVOID arg)
{
	ring_stress_producer((struct ring_stress *)arg);
	return 0;
}

static DWORD WINAPI ring_stress_consumer_entry(LPVOID arg)
{
	ring_stress_consumer((struct ring_stress *)arg);
	return 0;
}
#else
static void *ring_stress_producer_entry(void *arg)
{
	ring_stress_producer((struct ring_stress *)arg);
	return NULL;
}

static void *ring_stress_consumer_entry(void *arg)
{
	ring_stress_consumer((struct ring_stress *)arg);
	return NULL;
}
#endif

static void test_concurrent_stress(void)
{
	/* Small ring so pushes overflow and the indices wrap many times; the
	 * producer and consumer run at the same time. */
	const size_t capacity = 256;
	const size_t total = 300000;
	struct master_mix_ring ring;
	CHECK(master_mix_ring_init(&ring, 2, capacity));
	struct ring_stress state;
	memset(&state, 0, sizeof(state));
	state.ring = &ring;
	state.total = total;

#if defined(_WIN32)
	HANDLE producer = CreateThread(NULL, 0, ring_stress_producer_entry,
				       &state, 0, NULL);
	HANDLE consumer = CreateThread(NULL, 0, ring_stress_consumer_entry,
				       &state, 0, NULL);
	CHECK(producer != NULL && consumer != NULL);
	if (producer && consumer) {
		WaitForSingleObject(producer, INFINITE);
		WaitForSingleObject(consumer, INFINITE);
	}
	if (producer)
		CloseHandle(producer);
	if (consumer)
		CloseHandle(consumer);
#else
	pthread_t producer;
	pthread_t consumer;
	CHECK(pthread_create(&producer, NULL,
			     ring_stress_producer_entry, &state) == 0);
	CHECK(pthread_create(&consumer, NULL,
			     ring_stress_consumer_entry, &state) == 0);
	(void)pthread_join(producer, NULL);
	(void)pthread_join(consumer, NULL);
#endif

	CHECK(state.failures == 0);
	CHECK(state.received > 0);
	CHECK(state.received == (size_t)((long long)total -
					  (long long)master_mix_ring_dropped_frames(
						  &ring)));
	CHECK(master_mix_ring_available(&ring) == 0);
	master_mix_ring_free(&ring);
}

int main(void)
{
	test_init_validation();
	test_stereo_interleaving_and_blocks();
	test_overflow_drops_and_counts();
	test_wraparound_many_small_blocks();
	test_missing_plane_is_silence();
	test_partial_blocks_and_partial_reads();
	test_concurrent_stress();

	if (g_failures) {
		fprintf(stderr, "%d of %d checks failed\n", g_failures,
			g_checks);
		return 1;
	}
	printf("ring: %d checks passed\n", g_checks);
	return 0;
}
