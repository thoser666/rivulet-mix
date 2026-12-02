/*
 * Master Audio Mix plugin for OBS Studio - "Trim All Sources" bookkeeping
 *
 * Which sources are currently scaled by the master fader, what their own fader
 * values (the "base volumes") are, and the journal that keeps those base
 * volumes across sessions. Kept free of OBS dependencies so it can be
 * unit-tested standalone (tests/test_master_mix_trim.c).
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
#include <stddef.h>

/**
 * One source scaled by the trim. Sources are identified by an opaque pointer
 * that the caller owns (the OBS source); this unit never dereferences it.
 *
 * A zero-initialised struct is a valid empty list. All memory is owned here
 * and released by master_mix_trim_free().
 */
struct master_mix_trim_entry {
	const void *source;
	float base_volume;
};

struct master_mix_trim {
	struct master_mix_trim_entry *entries;
	size_t count;
	size_t cap;
};

/** Index of @p source in the list, or -1 when it is not tracked. */
ptrdiff_t master_mix_trim_find(const struct master_mix_trim *trim,
			       const void *source);

/**
 * Adds @p source with the given base volume and returns the new entry.
 * Returns NULL when the source is already tracked or on allocation failure.
 */
struct master_mix_trim_entry *master_mix_trim_add(
	struct master_mix_trim *trim, const void *source, float base_volume);

/**
 * Removes @p source. The last entry is moved into the freed slot (the order
 * is irrelevant), so this is O(n) and never allocates. Returns true when the
 * source was tracked.
 */
bool master_mix_trim_remove(struct master_mix_trim *trim, const void *source);

/**
 * Recomputes the base volume of @p source from a new *actual* volume, so the
 * user's own fader stays the source of truth while the trim is active:
 * base = volume / gain (base = volume when the gain is 0). Returns false when
 * the source is not tracked.
 */
bool master_mix_trim_rebase(struct master_mix_trim *trim, const void *source,
			    float volume, float gain);

/** The volume @p entry should have while the trim is active. */
float master_mix_trim_target(const struct master_mix_trim_entry *entry,
			     float gain);

const struct master_mix_trim_entry *
master_mix_trim_at(const struct master_mix_trim *trim, size_t index);
size_t master_mix_trim_count(const struct master_mix_trim *trim);

/** Forgets all entries (their memory is reused, not freed). */
void master_mix_trim_clear(struct master_mix_trim *trim);

/** Releases the entry array. */
void master_mix_trim_free(struct master_mix_trim *trim);

/** Applies @p volume to @p source (OBS in the plugin, a fake in the tests). */
typedef void (*master_mix_trim_apply_fn)(const void *source, float volume,
					 void *context);

/**
 * Puts every tracked source back to its pre-trim base volume, in list order,
 * through @p apply. The list itself is left alone - the caller owns the OBS
 * signal handlers and disconnects them when it drops the entries. Returns the
 * number of sources restored (0 without a list or an apply function).
 *
 * This is the half of "undo the trim" that has to reach OBS before the scene
 * collection is written: OBS emits SCENE_COLLECTION_CHANGING immediately
 * before it saves the outgoing collection, so restoring there is what keeps
 * that file untrimmed. Done afterwards, only a journal repair on the next
 * start could fix it - and the journal is stored per profile, not per
 * collection, so it has no room for two collections at once.
 */
size_t master_mix_trim_restore_bases(const struct master_mix_trim *trim,
				     master_mix_trim_apply_fn apply,
				     void *context);

/**
 * Persisted "Trim All Sources" journal.
 *
 * Trim mode scales the *source volumes*, and OBS writes the scene collection
 * to disk before the exit event (and on every save the user triggers). A
 * session that ends while trimming therefore leaves the scaled volumes in the
 * scene file, and undoing the trim at exit is too late to affect that file.
 *
 * The journal keeps the pre-trim volume of every source; the next start
 * repairs the source volumes from it, so the user's own faders come back even
 * though the scene file was saved with the trimmed ones.
 *
 * Journal format v2 links a source by its OBS *UUID* and keeps the name only
 * as a fallback for the entries of format v1 (which had nothing else). OBS
 * assigns the UUID when the source is created, persists it in the scene
 * collection and keeps it across renames and restarts, so a renamed source is
 * still repaired - the case v1 could only handle by counting misses.
 *
 * A zero-initialised struct is a valid, inactive journal.
 */
struct master_mix_trim_journal_entry {
	/**
	 * OBS UUID of the source (format v2), or NULL for an entry that was
	 * written by format v1 or read from a v1 file. Only name-matched
	 * entries may fall back to their name during repair (see
	 * master_mix_journal_add_with_uuid).
	 */
	char *uuid;
	char *name;
	float volume;

	/**
	 * How many starts in a row could not find a source for this name.
	 * Repair counts them and retires the entry at
	 * MASTER_MIX_JOURNAL_MAX_MISSES, so a renamed or deleted source does
	 * not leave a stale volume in the profile forever: the name is the
	 * only link the journal has, and a source that later takes the old
	 * name must not inherit a stranger's fader value.
	 */
	unsigned misses;
};

/**
 * How many starts a journal entry may go unmatched before repair retires it.
 * Three starts is long enough for a source that only lives in another scene
 * collection to show up again, and short enough that a stale name cannot
 * linger in the profile for months.
 */
#define MASTER_MIX_JOURNAL_MAX_MISSES 3

/**
 * Version of the journal layout written to the settings file.
 *
 *   1 - one entry per source *name* (implicit: the file had no version
 *       field), so a rename made the volume unrecoverable;
 *   2 - one entry per source *UUID*, with the name kept for display and as
 *       the fallback of entries that still carry no UUID.
 *
 * The reader accepts both: a file without the field is a v1 file, and its
 * entries simply have no UUID (NULL). Nothing has to be migrated by hand -
 * the next save writes the v2 layout with the UUIDs it could resolve.
 */
#define MASTER_MIX_TRIM_JOURNAL_VERSION 2

struct master_mix_trim_journal {
	struct master_mix_trim_journal_entry *entries;
	size_t count;
	size_t cap;

	/** True while the journal holds repair data. */
	bool active;

	/** Master gain that was applied when the journal was captured. */
	float gain;
};

/** Resolves a tracked source to the name the journal stores. */
typedef const char *(*master_mix_trim_name_fn)(const void *source,
					       void *context);

/**
 * Resolves a tracked source to its OBS UUID (format v2). May return NULL or
 * an empty string for a source without one; the entry is then stored without
 * a UUID, i.e. as a name-only entry.
 */
typedef const char *(*master_mix_trim_uuid_fn)(const void *source,
					       void *context);

/**
 * Replaces the journal with a snapshot of @p trim: one entry per source, in
 * the order of the list. Sources whose name cannot be resolved are skipped,
 * because they could never be matched on the next start. @p uuid_of may be
 * NULL (the journal then stores name-only entries). Returns the number of
 * entries stored; the journal is inactive when that is 0.
 */
size_t master_mix_journal_capture(struct master_mix_trim_journal *journal,
				  const struct master_mix_trim *trim,
				  master_mix_trim_name_fn name_of,
				  master_mix_trim_uuid_fn uuid_of, void *context,
				  float gain);

/**
 * Appends one entry (used when reading the journal back from settings).
 * @p uuid may be NULL or empty for an entry written by journal format v1;
 * such an entry can only ever be matched by its name.
 *
 * Returns false for an empty name, for a UUID that is already journaled, for
 * a name that is already journaled (the name stays the unambiguous repair
 * fallback, otherwise two entries could apply different volumes to the same
 * fader) and on allocation failure.
 */
bool master_mix_journal_add_with_uuid(struct master_mix_trim_journal *journal,
				      const char *uuid, const char *name,
				      float volume);

/** master_mix_journal_add_with_uuid() without a UUID (format v1 entry). */
bool master_mix_journal_add(struct master_mix_trim_journal *journal,
			    const char *name, float volume);

/** Index of the journal entry stored for @p name, or -1 when there is none. */
ptrdiff_t master_mix_journal_find(const struct master_mix_trim_journal *journal,
				  const char *name);

/** Index of the journal entry stored for @p uuid, or -1 when there is none. */
ptrdiff_t master_mix_journal_find_uuid(
	const struct master_mix_trim_journal *journal, const char *uuid);

/**
 * Records that repair could not find a source for the entry at @p index.
 * Returns true when the entry is now expired - it has been missing for
 * MASTER_MIX_JOURNAL_MAX_MISSES starts - and should be dropped instead of
 * kept for a later start. A position out of range, or a missing journal,
 * reports false: there is nothing to expire.
 */
bool master_mix_journal_note_miss(struct master_mix_trim_journal *journal,
				  size_t index);

/**
 * Drops the entry at @p index and frees its UUID and name (the last entry is
 * moved into the freed slot, the order is irrelevant). Repair uses this to
 * retire exactly the entries it applied, so base volumes of sources that are
 * not present right now survive for a later start. The journal becomes
 * inactive once it runs empty.
 */
bool master_mix_journal_remove(struct master_mix_trim_journal *journal,
			       size_t index);

/** Frees the names and marks the journal inactive. */
void master_mix_journal_clear(struct master_mix_trim_journal *journal);

/** Frees the names and the entry array. */
void master_mix_journal_free(struct master_mix_trim_journal *journal);

/**
 * Whether a settings load has to undo the live trim first, i.e. whether this
 * is a profile switch (not the first load of the session) while trim mode is
 * active.
 *
 * The tracked base volumes then belong to the profile being left, while the
 * journal about to be adopted belongs to the one being entered. Keeping the
 * mode on would leave every source scaled under a journal that does not
 * describe it, with the master bus gain still bypassed, and the next save
 * would write those foreign volumes into the new profile. The faders are
 * restored instead; the old profile keeps its journal on disk for a session
 * that ended trimmed.
 */
bool master_mix_trim_should_restore_on_profile_switch(bool first_load,
						      bool live_trimming);

/**
 * Whether trim mode may be resumed after a repair: only on the first load of
 * the session, only when the previous session ended with the mode on, and only
 * when the whole journal could be applied - a source that is still scaled
 * would otherwise turn its trimmed volume into the new base volume.
 */
bool master_mix_trim_should_resume(bool first_load, bool was_trimming,
				   bool journal_fully_applied);
