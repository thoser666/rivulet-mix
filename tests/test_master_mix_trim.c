/*
 * Unit tests for the "Trim All Sources" bookkeeping (src/master-mix-trim.c)
 *
 * No OBS dependency: the source identity is an opaque pointer, so these tests
 * use plain ints as stand-ins and a fake name provider for the journal.
 *
 * Copyright (C) 2026 Steffen Brumm
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "master-mix-trim.h"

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

#define CHECK_NEAR(a, b, eps)                                                \
	do {                                                                 \
		g_checks++;                                                  \
		const double _a = (a);                                       \
		const double _b = (b);                                       \
		if (fabs(_a - _b) > (eps)) {                                 \
			g_failures++;                                        \
			fprintf(stderr, "FAIL %s:%d: |%g - %g| > %g\n",      \
				__FILE__, __LINE__, _a, _b, (double)(eps));  \
		}                                                            \
	} while (0)

/* Stand-ins for OBS sources: only their address is ever used. */
static int s_sources[8];

static const void *src(int index)
{
	return &s_sources[index];
}

/* ---------------------------------------------------------------------- */
/* Trim list                                                               */
/* ---------------------------------------------------------------------- */

static void test_empty_list(void)
{
	struct master_mix_trim trim = {0};

	CHECK(master_mix_trim_count(&trim) == 0);
	CHECK(master_mix_trim_find(&trim, src(0)) == -1);
	CHECK(master_mix_trim_at(&trim, 0) == NULL);
	CHECK(!master_mix_trim_remove(&trim, src(0)));
	CHECK(!master_mix_trim_rebase(&trim, src(0), 1.0f, 0.5f));
}

static void test_add_and_find(void)
{
	struct master_mix_trim trim = {0};

	struct master_mix_trim_entry *entry =
		master_mix_trim_add(&trim, src(1), 0.75f);
	CHECK(entry != NULL);
	CHECK_NEAR(entry->base_volume, 0.75f, 1e-6);
	CHECK(master_mix_trim_count(&trim) == 1);
	CHECK(master_mix_trim_find(&trim, src(1)) == 0);

	/* Adding the same source twice must not duplicate it. */
	CHECK(master_mix_trim_add(&trim, src(1), 0.25f) == NULL);
	CHECK(master_mix_trim_count(&trim) == 1);
	CHECK_NEAR(master_mix_trim_at(&trim, 0)->base_volume, 0.75f, 1e-6);

	master_mix_trim_free(&trim);
	CHECK(trim.entries == NULL);
	CHECK(master_mix_trim_count(&trim) == 0);
}

static void test_remove_moves_the_last_entry(void)
{
	struct master_mix_trim trim = {0};

	master_mix_trim_add(&trim, src(0), 0.1f);
	master_mix_trim_add(&trim, src(1), 0.2f);
	master_mix_trim_add(&trim, src(2), 0.3f);
	CHECK(master_mix_trim_count(&trim) == 3);

	/* Removing from the middle swaps the last entry into the freed slot,
	 * which is what keeps removal allocation free. */
	CHECK(master_mix_trim_remove(&trim, src(1)));
	CHECK(master_mix_trim_count(&trim) == 2);
	CHECK(master_mix_trim_find(&trim, src(1)) == -1);
	CHECK(master_mix_trim_find(&trim, src(2)) == 1);
	CHECK_NEAR(master_mix_trim_at(&trim, 1)->base_volume, 0.3f, 1e-6);

	/* Removing the last one. */
	CHECK(master_mix_trim_remove(&trim, src(2)));
	CHECK(master_mix_trim_count(&trim) == 1);
	CHECK(master_mix_trim_find(&trim, src(0)) == 0);

	/* And an unknown source. */
	CHECK(!master_mix_trim_remove(&trim, src(5)));

	master_mix_trim_free(&trim);
}

static void test_rebase_keeps_the_user_fader(void)
{
	struct master_mix_trim trim = {0};
	master_mix_trim_add(&trim, src(0), 1.0f);

	/* The user moves the source fader while the master fader is at 50 %:
	 * the new actual volume is 0.4, so the base is 0.8. */
	CHECK(master_mix_trim_rebase(&trim, src(0), 0.4f, 0.5f));
	CHECK_NEAR(master_mix_trim_at(&trim, 0)->base_volume, 0.8f, 1e-6);

	/* A zero gain cannot be divided by; the volume is the base then. */
	CHECK(master_mix_trim_rebase(&trim, src(0), 0.6f, 0.0f));
	CHECK_NEAR(master_mix_trim_at(&trim, 0)->base_volume, 0.6f, 1e-6);

	/* Unknown sources are ignored. */
	CHECK(!master_mix_trim_rebase(&trim, src(3), 1.0f, 1.0f));

	master_mix_trim_free(&trim);
}

static void test_target_applies_the_gain(void)
{
	struct master_mix_trim trim = {0};
	master_mix_trim_add(&trim, src(0), 0.5f);

	const struct master_mix_trim_entry *entry =
		master_mix_trim_at(&trim, 0);
	CHECK_NEAR(master_mix_trim_target(entry, 1.2f), 0.6f, 1e-6);
	CHECK_NEAR(master_mix_trim_target(entry, 1.0f), 0.5f, 1e-6);
	CHECK_NEAR(master_mix_trim_target(entry, 0.0f), 0.0f, 1e-6);
	CHECK_NEAR(master_mix_trim_target(NULL, 1.2f), 0.0f, 1e-6);

	master_mix_trim_free(&trim);
}

static void test_clear_keeps_the_allocation(void)
{
	struct master_mix_trim trim = {0};
	master_mix_trim_add(&trim, src(0), 0.5f);

	void *allocation = trim.entries;
	master_mix_trim_clear(&trim);
	CHECK(master_mix_trim_count(&trim) == 0);
	CHECK(trim.entries == allocation);
	CHECK(trim.cap >= 1);

	master_mix_trim_free(&trim);
}

/* ---------------------------------------------------------------------- */
/* Journal                                                                 */
/* ---------------------------------------------------------------------- */

/* Source 2 has no name, like a source OBS cannot report a name for. */
static const char *fake_name(const void *source, void *context)
{
	(void)context;
	if (source == src(0))
		return "Mic";
	if (source == src(1))
		return "Game";
	if (source == src(2))
		return NULL;
	if (source == src(3))
		return "";
	return "Unknown";
}

/* Source UUIDs (journal format v2). Two sources may report the same name
 * ("Unknown"), so they get distinct UUIDs; source 2/3 have none, like a
 * source that predates OBS 29.1. */
static const char *fake_uuid(const void *source, void *context)
{
	(void)context;
	if (source == src(0))
		return "uuid-mic";
	if (source == src(1))
		return "uuid-game";
	if (source == src(2))
		return NULL;
	if (source == src(3))
		return "";
	if (source == src(4))
		return "uuid-unknown-1";
	if (source == src(5))
		return "uuid-unknown-2";
	return "uuid-other";
}

static void test_journal_capture(void)
{
	struct master_mix_trim trim = {0};
	struct master_mix_trim_journal journal = {0};

	master_mix_trim_add(&trim, src(0), 1.0f);
	master_mix_trim_add(&trim, src(1), 0.5f);
	master_mix_trim_add(&trim, src(2), 0.25f);
	master_mix_trim_add(&trim, src(3), 0.125f);

	CHECK(master_mix_journal_capture(&journal, &trim, fake_name, fake_uuid, NULL,
					 0.8f) == 2);
	CHECK(journal.count == 2);
	CHECK(journal.active);
	CHECK_NEAR(journal.gain, 0.8f, 1e-6);

	/* Named entries keep their pre-trim volume and carry the UUID that
	 * links them across renames (journal format v2). */
	CHECK(strcmp(journal.entries[0].name, "Mic") == 0);
	CHECK_NEAR(journal.entries[0].volume, 1.0f, 1e-6);
	CHECK(strcmp(journal.entries[0].uuid, "uuid-mic") == 0);
	CHECK(strcmp(journal.entries[1].name, "Game") == 0);
	CHECK_NEAR(journal.entries[1].volume, 0.5f, 1e-6);
	CHECK(strcmp(journal.entries[1].uuid, "uuid-game") == 0);

	/* Capturing again replaces the snapshot instead of appending. */
	CHECK(master_mix_journal_capture(&journal, &trim, fake_name, fake_uuid, NULL,
					 1.0f) == 2);
	CHECK(journal.count == 2);
	CHECK_NEAR(journal.gain, 1.0f, 1e-6);

	master_mix_journal_free(&journal);
	master_mix_trim_free(&trim);
	CHECK(journal.entries == NULL);
	CHECK(journal.count == 0);
	CHECK(!journal.active);
}

static void test_journal_capture_empty_and_unnamed(void)
{
	struct master_mix_trim trim = {0};
	struct master_mix_trim_journal journal = {0};

	/* Nothing tracked: nothing to repair on the next start. */
	CHECK(master_mix_journal_capture(&journal, &trim, fake_name, fake_uuid, NULL,
					 1.0f) == 0);
	CHECK(!journal.active);
	CHECK(journal.count == 0);

	/* Only unnamed sources: likewise nothing matchable. */
	master_mix_trim_add(&trim, src(2), 0.5f);
	master_mix_trim_add(&trim, src(3), 0.5f);
	CHECK(master_mix_journal_capture(&journal, &trim, fake_name, fake_uuid, NULL,
					 1.0f) == 0);
	CHECK(!journal.active);

	/* A missing name provider must not crash. */
		CHECK(master_mix_journal_capture(&journal, &trim, NULL, NULL, NULL,
					 1.0f) == 0);

	master_mix_journal_free(&journal);
	master_mix_trim_free(&trim);
}

static void test_journal_add_and_clear(void)
{
	struct master_mix_trim_journal journal = {0};

	CHECK(master_mix_journal_add(&journal, "Mic", 1.0f));
	CHECK(master_mix_journal_add(&journal, "Game", 0.5f));
	CHECK(journal.count == 2);
	CHECK(journal.active);
	CHECK(strcmp(journal.entries[1].name, "Game") == 0);
	CHECK_NEAR(journal.entries[1].volume, 0.5f, 1e-6);

	/* Empty or missing names cannot be matched later. */
	CHECK(!master_mix_journal_add(&journal, "", 1.0f));
	CHECK(!master_mix_journal_add(&journal, NULL, 1.0f));
	CHECK(journal.count == 2);

	master_mix_journal_clear(&journal);
	CHECK(journal.count == 0);
	CHECK(!journal.active);
	CHECK_NEAR(journal.gain, 0.0f, 1e-6);

	/* The allocation is reused after a clear. */
	void *allocation = journal.entries;
	CHECK(master_mix_journal_add(&journal, "Mic", 1.0f));
	CHECK(journal.entries == allocation);

	master_mix_journal_free(&journal);
}

static void test_journal_remove_retires_entries(void)
{
	struct master_mix_trim_journal journal = {0};

	CHECK(master_mix_journal_add(&journal, "Mic", 1.0f));
	CHECK(master_mix_journal_add(&journal, "Game", 0.5f));
	CHECK(master_mix_journal_add(&journal, "Music", 0.25f));

	/* Repair retires what it applied; the last entry moves into the freed
	 * slot, so removal never allocates. */
	CHECK(master_mix_journal_remove(&journal, 1));
	CHECK(journal.count == 2);
	CHECK(strcmp(journal.entries[0].name, "Mic") == 0);
	CHECK(strcmp(journal.entries[1].name, "Music") == 0);
	CHECK(master_mix_journal_remove(&journal, 0));
	CHECK(journal.count == 1);
	CHECK(strcmp(journal.entries[0].name, "Music") == 0);
	CHECK(journal.active);

	/* The journal is inactive once nothing is left to repair. */
	CHECK(master_mix_journal_remove(&journal, 0));
	CHECK(journal.count == 0);
	CHECK(!journal.active);
	CHECK(!master_mix_journal_remove(&journal, 0));

	master_mix_journal_free(&journal);
}

static void test_journal_round_trip_values(void)
{
	struct master_mix_trim trim = {0};
	struct master_mix_trim_journal journal = {0};

	master_mix_trim_add(&trim, src(0), 1.0f);
	master_mix_journal_capture(&journal, &trim, fake_name, fake_uuid, NULL, 0.5f);

	/* What the settings writer stores and the repair reads back. */
	CHECK(strcmp(journal.entries[0].name, "Mic") == 0);
	CHECK_NEAR(journal.entries[0].volume, 1.0f, 1e-6);

	master_mix_journal_free(&journal);
	master_mix_trim_free(&trim);
}

/* One entry per name: repair applies a journal entry to the source that
 * carries its name, so two entries for one name could apply two different
 * volumes to the same fader. */
static void test_journal_names_are_unique(void)
{
	struct master_mix_trim_journal journal = {0};

	CHECK(master_mix_journal_add(&journal, "Mic", 1.0f));
	CHECK(master_mix_journal_find(&journal, "Mic") == 0);
	CHECK(!master_mix_journal_add(&journal, "Mic", 0.5f));
	CHECK(journal.count == 1);
	CHECK_NEAR(journal.entries[0].volume, 1.0f, 1e-6);
	CHECK(journal.entries[0].misses == 0);

	CHECK(master_mix_journal_find(&journal, "Game") == -1);
	CHECK(master_mix_journal_find(&journal, "") == -1);
	CHECK(master_mix_journal_find(&journal, NULL) == -1);
	CHECK(master_mix_journal_find(NULL, "Mic") == -1);

	master_mix_journal_free(&journal);
}

/* Two sources can report the same name (a scene and a nested copy of it).
 * Capturing must keep the first one only, so the snapshot never contains an
 * ambiguous name. */
static void test_journal_capture_dedupes_names(void)
{
	struct master_mix_trim trim = {0};
	struct master_mix_trim_journal journal = {0};

	master_mix_trim_add(&trim, src(0), 1.0f); /* "Mic" */
	master_mix_trim_add(&trim, src(4), 0.4f); /* "Unknown" */
	master_mix_trim_add(&trim, src(5), 0.9f); /* "Unknown" too */

	CHECK(master_mix_journal_capture(&journal, &trim, fake_name, fake_uuid, NULL,
					 1.0f) == 2);
	CHECK(journal.count == 2);
	CHECK(strcmp(journal.entries[0].name, "Mic") == 0);
	CHECK(strcmp(journal.entries[1].name, "Unknown") == 0);
	CHECK_NEAR(journal.entries[1].volume, 0.4f, 1e-6);

	master_mix_journal_free(&journal);
	master_mix_trim_free(&trim);
}

/* The rename case of journal format v1, which only knew names: a source that
 * was renamed between two sessions cannot be matched. The repair must keep
 * its entry (the volume may still be needed later) and must not touch any
 * other entry. Format v2 fixes this through the source UUID - see
 * test_journal_v2_matching().
 *
 * This mirrors the loop in trim_journal_repair() without OBS: "Mic" and
 * "Music" still exist, "Game" now answers to "Game (alt)". */
static void test_journal_renamed_source_is_kept_not_applied(void)
{
	struct master_mix_trim_journal journal = {0};
	CHECK(master_mix_journal_add(&journal, "Mic", 1.0f));
	CHECK(master_mix_journal_add(&journal, "Game", 0.5f));
	CHECK(master_mix_journal_add(&journal, "Music", 0.25f));

	const char *present[] = {"Mic", "Game (alt)", "Music"};
	const size_t present_count = sizeof(present) / sizeof(present[0]);

	bool applied_mic = false;
	bool applied_game = false;
	bool applied_music = false;

	size_t i = 0;
	while (i < journal.count) {
		const struct master_mix_trim_journal_entry *entry =
			&journal.entries[i];

		bool found = false;
		for (size_t p = 0; p < present_count; p++) {
			if (strcmp(present[p], entry->name) == 0) {
				found = true;
				break;
			}
		}

		if (found) {
			if (strcmp(entry->name, "Mic") == 0) {
				applied_mic = true;
				CHECK_NEAR(entry->volume, 1.0f, 1e-6);
			} else if (strcmp(entry->name, "Music") == 0) {
				applied_music = true;
				CHECK_NEAR(entry->volume, 0.25f, 1e-6);
			} else {
				applied_game = true;
			}
			master_mix_journal_remove(&journal, i);
			continue;
		}

		/* Renamed away: keep the entry with its volume, count a miss. */
		CHECK(!master_mix_journal_note_miss(&journal, i));
		i++;
	}

	CHECK(applied_mic);
	CHECK(applied_music);
	CHECK(!applied_game);

	/* Only the renamed entry is left, unapplied and still serialisable. */
	CHECK(journal.count == 1);
	CHECK(journal.active);
	CHECK(strcmp(journal.entries[0].name, "Game") == 0);
	CHECK_NEAR(journal.entries[0].volume, 0.5f, 1e-6);
	CHECK(journal.entries[0].misses == 1);
	CHECK(master_mix_journal_find(&journal, "Game") == 0);
	CHECK(master_mix_journal_find(&journal, "Mic") == -1);

	master_mix_journal_free(&journal);
}

/* An entry that stays unmatched is counted per start and retired at the limit,
 * so a stale name cannot linger in the profile and hand its volume to a source
 * that takes the name years later. */
static void test_journal_misses_expire(void)
{
	struct master_mix_trim_journal journal = {0};
	CHECK(master_mix_journal_add(&journal, "Gone", 0.7f));

	for (unsigned i = 1; i < MASTER_MIX_JOURNAL_MAX_MISSES; i++)
		CHECK(!master_mix_journal_note_miss(&journal, 0));
	CHECK(journal.entries[0].misses == MASTER_MIX_JOURNAL_MAX_MISSES - 1);
	CHECK(master_mix_journal_note_miss(&journal, 0));
	CHECK(journal.entries[0].misses == MASTER_MIX_JOURNAL_MAX_MISSES);

	/* Repair drops the entry once note_miss() reports expiry. */
	CHECK(master_mix_journal_remove(&journal, 0));
	CHECK(journal.count == 0);
	CHECK(!journal.active);

	/* Out of range or missing journal: nothing to expire. */
	CHECK(!master_mix_journal_note_miss(&journal, 0));
	CHECK(!master_mix_journal_note_miss(NULL, 0));

	master_mix_journal_free(&journal);
}

/* Identity of journal format v2 entries: one per UUID, and the name stays
 * unique because it is what repair falls back to for entries without a UUID. */
static void test_journal_uuid_identity(void)
{
	struct master_mix_trim_journal journal = {0};

	CHECK(master_mix_journal_add_with_uuid(&journal, "uuid-mic", "Mic", 0.5f));
	CHECK(strcmp(journal.entries[0].uuid, "uuid-mic") == 0);
	CHECK(master_mix_journal_find_uuid(&journal, "uuid-mic") == 0);
	CHECK(master_mix_journal_find_uuid(&journal, "uuid-game") == -1);
	/* An empty/missing UUID is never a lookup key. */
	CHECK(master_mix_journal_find_uuid(&journal, "") == -1);
	CHECK(master_mix_journal_find_uuid(&journal, NULL) == -1);
	CHECK(master_mix_journal_find_uuid(NULL, "uuid-mic") == -1);

	/* The same UUID under a new name is still the same source. */
	CHECK(!master_mix_journal_add_with_uuid(&journal, "uuid-mic",
						"Mic renamed", 0.9f));
	CHECK(journal.count == 1);
	/* The same name under a different UUID would make the name fallback
	 * ambiguous. */
	CHECK(!master_mix_journal_add_with_uuid(&journal, "uuid-other", "Mic",
						0.9f));
	CHECK(journal.count == 1);

	/* A format v1 entry (name only) has no UUID at all. */
	CHECK(master_mix_journal_add(&journal, "Game", 0.25f));
	CHECK(journal.entries[1].uuid == NULL);
	CHECK(master_mix_journal_find_uuid(&journal, "uuid-mic") == 0);

	master_mix_journal_free(&journal);
}

/* Mirrors the resolution in trim_journal_repair() without OBS: the UUID is
 * the primary link, the name is only used for entries that have no UUID.
 */
static bool find_present(const struct master_mix_trim_journal_entry *entry,
			 const char *const *uuids, const char *const *names,
			 size_t count)
{
	const bool has_uuid = entry->uuid && *entry->uuid;

	for (size_t i = 0; i < count; i++) {
		if (has_uuid) {
			if (strcmp(uuids[i], entry->uuid) == 0)
				return true;
		} else if (strcmp(names[i], entry->name) == 0) {
			return true;
		}
	}
	return false;
}

/* Journal format v2: a renamed source keeps its UUID, so its volume comes
 * back. A source that was deleted and whose name was later taken by a
 * *different* source must not inherit the stored volume, so a v2 entry never
 * falls back to its name. */
static void test_journal_v2_matching(void)
{
	struct master_mix_trim_journal journal = {0};
	CHECK(master_mix_journal_add_with_uuid(&journal, "uuid-mic", "Mic",
						1.0f));
	CHECK(master_mix_journal_add(&journal, "Legacy", 0.5f));

	/* Renamed source: same UUID, different name. */
	const char *renamed_uuids[] = {"uuid-mic"};
	const char *renamed_names[] = {"Mic (new)"};
	CHECK(find_present(&journal.entries[0], renamed_uuids, renamed_names, 1));

	/* New source that took the old name: different UUID, so the v2 entry
	 * stays unmatched instead of applying a stranger's volume. */
	const char *reused_uuids[] = {"uuid-new"};
	const char *reused_names[] = {"Mic"};
	CHECK(!find_present(&journal.entries[0], reused_uuids, reused_names, 1));

	/* A v1 entry has nothing but its name, so that is still matched. */
	const char *legacy_uuids[] = {"uuid-legacy"};
	const char *legacy_names[] = {"Legacy"};
	CHECK(find_present(&journal.entries[1], legacy_uuids, legacy_names, 1));

	master_mix_journal_free(&journal);
}

/* A source without a UUID (an OBS version before 29.1, or a provider that
 * cannot resolve one) is still journaled - just name-only. */
static void test_journal_capture_without_uuids(void)
{
	struct master_mix_trim trim = {0};
	struct master_mix_trim_journal journal = {0};

	master_mix_trim_add(&trim, src(0), 0.8f);
	CHECK(master_mix_journal_capture(&journal, &trim, fake_name, NULL, NULL,
					 1.0f) == 1);
	CHECK(journal.entries[0].uuid == NULL);
	CHECK(strcmp(journal.entries[0].name, "Mic") == 0);
	CHECK_NEAR(journal.entries[0].volume, 0.8f, 1e-6);

	master_mix_journal_free(&journal);
	master_mix_trim_free(&trim);
}

/* The two decisions master_mix_load_settings() gets wrong easily: when a
 * profile switch has to undo the live trim, and when the mode may be resumed. */
static void test_load_policy(void)
{
	/* Restore only when leaving a profile whose trim is still live - never
	 * on the first load (there the journal repair does it). */
	CHECK(!master_mix_trim_should_restore_on_profile_switch(true, false));
	CHECK(!master_mix_trim_should_restore_on_profile_switch(true, true));
	CHECK(!master_mix_trim_should_restore_on_profile_switch(false, false));
	CHECK(master_mix_trim_should_restore_on_profile_switch(false, true));

	/* Resume only on the first load, only when the previous session ended
	 * trimming, and only when every journaled volume is back. */
	CHECK(master_mix_trim_should_resume(true, true, true));
	CHECK(!master_mix_trim_should_resume(true, true, false));
	CHECK(!master_mix_trim_should_resume(true, false, true));
	CHECK(!master_mix_trim_should_resume(false, true, true));
}

/* Volumes the fake "OBS" sees, indexed like the source stand-ins. */
static float s_volumes[8];

static void record_volume(const void *source, float volume, void *context)
{
	(void)context;
	for (int i = 0; i < 8; i++)
		if (source == src(i))
			s_volumes[i] = volume;
}

/* A scene-collection switch destroys every tracked source, and OBS writes the
 * outgoing collection right after SCENE_COLLECTION_CHANGING. Restoring the
 * base volumes at that point is what keeps that file untrimmed; afterwards the
 * journal must describe the *new* collection only, because it is stored per
 * profile and its entries would otherwise be applied to the next collection's
 * sources.
 *
 * Mirrors master_mix_prepare_scene_collection_switch() without OBS:
 * restore_bases(), trim_clear(), journal_clear(), then a fresh capture. */
static void test_collection_switch_restores_before_the_save(void)
{
	struct master_mix_trim trim = {0};
	struct master_mix_trim_journal journal = {0};
	const float bases[3] = {1.0f, 0.5f, 0.25f};
	const void *sources[3] = {src(0), src(1), src(2)};

	/* Trimming at 50 %: tracked with the user's volumes, scaled on the
	 * sources - source 2 has no name, so it can never be journaled, but it
	 * must still be restored. */
	for (size_t i = 0; i < 3; i++) {
		master_mix_trim_add(&trim, sources[i], bases[i]);
		s_volumes[i] = bases[i] * 0.5f;
	}
	CHECK(master_mix_journal_capture(&journal, &trim, fake_name, fake_uuid,
					 NULL, 0.5f) == 2);

	/* The switch: the volumes go back before OBS saves the collection. */
	CHECK(master_mix_trim_restore_bases(&trim, record_volume, NULL) == 3);
	CHECK_NEAR(s_volumes[0], 1.0f, 1e-6);
	CHECK_NEAR(s_volumes[1], 0.5f, 1e-6);
	CHECK_NEAR(s_volumes[2], 0.25f, 1e-6);

	/* Restoring alone keeps the journal: the entries are dropped on
	 * purpose, once the volumes are back. */
	CHECK(journal.count == 2);
	master_mix_trim_clear(&trim);
	master_mix_journal_clear(&journal);
	CHECK(master_mix_trim_count(&trim) == 0);
	CHECK(!journal.active);
	CHECK(master_mix_journal_find(&journal, "Mic") == -1);

	/* The new collection starts from its own faders: the old snapshot must
	 * not leak a stored volume into a source that carries the same name. */
	master_mix_trim_add(&trim, src(1), 0.7f);
	master_mix_trim_add(&trim, src(4), 0.9f);
	CHECK(master_mix_journal_capture(&journal, &trim, fake_name, fake_uuid,
					 NULL, 0.5f) == 2);
	const ptrdiff_t game = master_mix_journal_find(&journal, "Game");
	CHECK(game >= 0);
	CHECK_NEAR(journal.entries[game].volume, 0.7f, 1e-6);

	/* No list, no callback: nothing to do rather than a crash. */
	CHECK(master_mix_trim_restore_bases(NULL, record_volume, NULL) == 0);
	CHECK(master_mix_trim_restore_bases(&trim, NULL, NULL) == 0);

	master_mix_journal_free(&journal);
	master_mix_trim_free(&trim);
}

/* ---------------------------------------------------------------------- */

int main(void)
{
	test_empty_list();
	test_add_and_find();
	test_remove_moves_the_last_entry();
	test_rebase_keeps_the_user_fader();
	test_target_applies_the_gain();
	test_clear_keeps_the_allocation();
	test_journal_capture();
	test_journal_capture_empty_and_unnamed();
	test_journal_add_and_clear();
	test_journal_remove_retires_entries();
	test_journal_round_trip_values();
	test_journal_names_are_unique();
	test_journal_capture_dedupes_names();
	test_journal_renamed_source_is_kept_not_applied();
	test_journal_misses_expire();
	test_journal_uuid_identity();
	test_journal_v2_matching();
	test_journal_capture_without_uuids();
	test_load_policy();
	test_collection_switch_restores_before_the_save();

	printf("%d checks, %d failures\n", g_checks, g_failures);
	return g_failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
