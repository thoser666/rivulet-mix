/*
 * Master Audio Mix plugin for OBS Studio - "Trim All Sources" bookkeeping
 *
 * Copyright (C) 2026 Steffen Brumm
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#include <stdlib.h>
#include <string.h>

#include "master-mix-trim.h"

/*
 * The units own their memory with plain malloc/realloc/free: they must not
 * depend on OBS' allocator (bfree()), because they also build and run in the
 * standalone test executables that have no OBS at all. Nothing outside this
 * file frees these arrays.
 */

/* Trim list */

ptrdiff_t master_mix_trim_find(const struct master_mix_trim *trim,
			       const void *source)
{
	if (!trim || !source)
		return -1;

	for (size_t i = 0; i < trim->count; i++) {
		if (trim->entries[i].source == source)
			return (ptrdiff_t)i;
	}
	return -1;
}

/* Grows the entry array so it can hold at least @p need entries. */
static bool trim_grow(struct master_mix_trim *trim, size_t need)
{
	if (trim->cap >= need)
		return true;

	size_t cap = trim->cap ? trim->cap : 8;
	while (cap < need)
		cap *= 2;

	struct master_mix_trim_entry *grown =
		realloc(trim->entries, cap * sizeof(*grown));
	if (!grown)
		return false;

	trim->entries = grown;
	trim->cap = cap;
	return true;
}

struct master_mix_trim_entry *master_mix_trim_add(
	struct master_mix_trim *trim, const void *source, float base_volume)
{
	if (!trim || !source)
		return NULL;
	if (master_mix_trim_find(trim, source) >= 0)
		return NULL;
	if (!trim_grow(trim, trim->count + 1))
		return NULL;

	struct master_mix_trim_entry *entry = &trim->entries[trim->count++];
	entry->source = source;
	entry->base_volume = base_volume;
	return entry;
}

bool master_mix_trim_remove(struct master_mix_trim *trim, const void *source)
{
	const ptrdiff_t index = master_mix_trim_find(trim, source);
	if (index < 0)
		return false;

	const size_t last = trim->count - 1;
	if ((size_t)index != last)
		trim->entries[index] = trim->entries[last];
	trim->count = last;
	return true;
}

bool master_mix_trim_rebase(struct master_mix_trim *trim, const void *source,
			    float volume, float gain)
{
	const ptrdiff_t index = master_mix_trim_find(trim, source);
	if (index < 0)
		return false;

	trim->entries[index].base_volume =
		gain > 0.0f ? volume / gain : volume;
	return true;
}

float master_mix_trim_target(const struct master_mix_trim_entry *entry,
			     float gain)
{
	return entry ? entry->base_volume * gain : 0.0f;
}

const struct master_mix_trim_entry *
master_mix_trim_at(const struct master_mix_trim *trim, size_t index)
{
	if (!trim || index >= trim->count)
		return NULL;
	return &trim->entries[index];
}

size_t master_mix_trim_count(const struct master_mix_trim *trim)
{
	return trim ? trim->count : 0;
}

void master_mix_trim_clear(struct master_mix_trim *trim)
{
	if (trim)
		trim->count = 0;
}

void master_mix_trim_free(struct master_mix_trim *trim)
{
	if (!trim)
		return;
	free(trim->entries);
	trim->entries = NULL;
	trim->count = 0;
	trim->cap = 0;
}

/* Journal */

static char *dup_string(const char *value)
{
	if (!value)
		return NULL;

	const size_t length = strlen(value);
	char *copy = malloc(length + 1);
	if (!copy)
		return NULL;

	memcpy(copy, value, length + 1);
	return copy;
}

static bool journal_grow(struct master_mix_trim_journal *journal, size_t need)
{
	if (journal->cap >= need)
		return true;

	size_t cap = journal->cap ? journal->cap : 8;
	while (cap < need)
		cap *= 2;

	struct master_mix_trim_journal_entry *grown =
		realloc(journal->entries, cap * sizeof(*grown));
	if (!grown)
		return false;

	journal->entries = grown;
	journal->cap = cap;
	return true;
}

ptrdiff_t master_mix_journal_find(const struct master_mix_trim_journal *journal,
				  const char *name)
{
	if (!journal || !name)
		return -1;

	for (size_t i = 0; i < journal->count; i++) {
		if (journal->entries[i].name &&
		    strcmp(journal->entries[i].name, name) == 0)
			return (ptrdiff_t)i;
	}
	return -1;
}

ptrdiff_t master_mix_journal_find_uuid(
	const struct master_mix_trim_journal *journal, const char *uuid)
{
	if (!journal || !uuid || !*uuid)
		return -1;

	for (size_t i = 0; i < journal->count; i++) {
		if (journal->entries[i].uuid &&
		    strcmp(journal->entries[i].uuid, uuid) == 0)
			return (ptrdiff_t)i;
	}
	return -1;
}

bool master_mix_journal_add_with_uuid(struct master_mix_trim_journal *journal,
				      const char *uuid, const char *name,
				      float volume)
{
	if (!journal || !name || !*name)
		return false;

	/* One entry per source: two of them would let repair apply two different
	 * volumes to the same source, and the last one would win by accident. */
	const bool has_uuid = uuid && *uuid;
	if (has_uuid && master_mix_journal_find_uuid(journal, uuid) >= 0)
		return false;
	/* Names stay unique too: the name is what repair falls back to for an
	 * entry without a UUID, and an ambiguous fallback could hit the wrong
	 * source. */
	if (master_mix_journal_find(journal, name) >= 0)
		return false;
	if (!journal_grow(journal, journal->count + 1))
		return false;

	char *uuid_copy = has_uuid ? dup_string(uuid) : NULL;
	if (has_uuid && !uuid_copy)
		return false;

	char *copy = dup_string(name);
	if (!copy) {
		free(uuid_copy);
		return false;
	}

	struct master_mix_trim_journal_entry *entry =
		&journal->entries[journal->count];
	entry->uuid = uuid_copy;
	entry->name = copy;
	entry->volume = volume;
	entry->misses = 0;
	journal->count++;
	journal->active = true;
	return true;
}

bool master_mix_journal_add(struct master_mix_trim_journal *journal,
			    const char *name, float volume)
{
	return master_mix_journal_add_with_uuid(journal, NULL, name, volume);
}

bool master_mix_journal_note_miss(struct master_mix_trim_journal *journal,
				  size_t index)
{
	if (!journal || index >= journal->count)
		return false;

	struct master_mix_trim_journal_entry *entry = &journal->entries[index];
	if (entry->misses < MASTER_MIX_JOURNAL_MAX_MISSES)
		entry->misses++;

	return entry->misses >= MASTER_MIX_JOURNAL_MAX_MISSES;
}

bool master_mix_journal_remove(struct master_mix_trim_journal *journal,
			       size_t index)
{
	if (!journal || index >= journal->count)
		return false;

	free(journal->entries[index].uuid);
	free(journal->entries[index].name);

	const size_t last = journal->count - 1;
	if (index != last)
		journal->entries[index] = journal->entries[last];
	journal->count = last;
	journal->active = journal->count > 0;
	return true;
}

void master_mix_journal_clear(struct master_mix_trim_journal *journal)
{
	if (!journal)
		return;

	for (size_t i = 0; i < journal->count; i++) {
		free(journal->entries[i].uuid);
		free(journal->entries[i].name);
	}
	journal->count = 0;
	journal->active = false;
	journal->gain = 0.0f;
}

void master_mix_journal_free(struct master_mix_trim_journal *journal)
{
	if (!journal)
		return;
	master_mix_journal_clear(journal);
	free(journal->entries);
	journal->entries = NULL;
	journal->cap = 0;
}

size_t master_mix_journal_capture(struct master_mix_trim_journal *journal,
				  const struct master_mix_trim *trim,
				  master_mix_trim_name_fn name_of,
				  master_mix_trim_uuid_fn uuid_of, void *context,
				  float gain)
{
	if (!journal)
		return 0;

	master_mix_journal_clear(journal);
	journal->gain = gain;

	const size_t count = master_mix_trim_count(trim);
	if (count == 0 || !name_of)
		return 0;
	if (!journal_grow(journal, count))
		return 0;

	for (size_t i = 0; i < count; i++) {
		const struct master_mix_trim_entry *entry =
			master_mix_trim_at(trim, i);
		const char *name = name_of(entry->source, context);
		/* Without a name the entry could never be matched again. */
		if (!name || !*name)
			continue;

		const char *uuid = uuid_of ? uuid_of(entry->source, context) : NULL;
		const bool has_uuid = uuid && *uuid;
		/* Two sources can report the same name (a scene and a nested
		 * copy), and the same source must not be stored twice through two
		 * different names. The journal keeps the first entry only, because
		 * a second one could never be told apart by repair. */
		if (has_uuid && master_mix_journal_find_uuid(journal, uuid) >= 0)
			continue;
		if (master_mix_journal_find(journal, name) >= 0)
			continue;

		char *uuid_copy = has_uuid ? dup_string(uuid) : NULL;
		if (has_uuid && !uuid_copy)
			continue;
		char *copy = dup_string(name);
		if (!copy) {
			free(uuid_copy);
			continue;
		}

		struct master_mix_trim_journal_entry *stored =
			&journal->entries[journal->count];
		stored->uuid = uuid_copy;
		stored->name = copy;
		stored->volume = entry->base_volume;
		/* A fresh snapshot starts with a clean miss count. */
		stored->misses = 0;
		journal->count++;
	}

	journal->active = journal->count > 0;
	return journal->count;
}

/* Undo
 *
 * A scene-collection switch destroys every tracked source, and OBS writes the
 * outgoing collection right after it announced the switch
 * (OBSBasic_SceneCollections::ChangeSceneCollection: OnEvent(CHANGING), then
 * SaveProjectNow). Putting the base volumes back at that point is therefore
 * the only way the file can still be saved with the user's own faders: after
 * the save, only the journal repair on a later start could undo the scaling -
 * and the journal holds one profile's worth of entries, not one collection's.
 */

size_t master_mix_trim_restore_bases(const struct master_mix_trim *trim,
				     master_mix_trim_apply_fn apply,
				     void *context)
{
	if (!trim || !apply)
		return 0;

	for (size_t i = 0; i < trim->count; i++)
		apply(trim->entries[i].source, trim->entries[i].base_volume,
		      context);

	return trim->count;
}

/* Load policy
 *
 * Both decisions are pure functions of what the load found, so the two edge
 * cases that used to be implicit - a profile switch while trimming, and a
 * journal that could only be applied in part - are unit-tested instead of
 * being re-derived from the glue every time. */

bool master_mix_trim_should_restore_on_profile_switch(bool first_load,
						      bool live_trimming)
{
	/* On the first load of a session there is no previous profile, and the
	 * journal repair is what puts the faders back; only a later load is a
	 * switch away from a profile whose trim is still live. */
	return !first_load && live_trimming;
}

bool master_mix_trim_should_resume(bool first_load, bool was_trimming,
				   bool journal_fully_applied)
{
	return first_load && was_trimming && journal_fully_applied;
}
