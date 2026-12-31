/*
 * Minimal OBS API stubs for the master-mix integration tests.
 *
 * Enough of libobs and obs-frontend-api to initialise the real master-mix.c,
 * persist settings in memory, open fake outputs, enumerate fake devices and
 * sources, and drive the retry/loop logic without OBS or Qt.
 */

#include "obs-stub.h"
#include "obs-stub-control.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------------------------------------------------------------------- */
/* Memory, logging, time, text                                             */

void *bzalloc(size_t size)
{
	return calloc(1, size ? size : 1);
}

char *bstrdup(const char *s)
{
	if (!s)
		return NULL;
	const size_t size = strlen(s) + 1;
	char *copy = malloc(size);
	if (copy)
		memcpy(copy, s, size);
	return copy;
}

void bfree(void *ptr)
{
	free(ptr);
}

void blog(int level, const char *format, ...)
{
	(void)level;
	(void)format;
}

const char *obs_module_text(const char *key)
{
	return key ? key : "";
}

static uint64_t g_time_ns = 1000000000000ULL;

uint64_t os_gettime_ns(void)
{
	return g_time_ns;
}

bool obs_get_audio_info(struct obs_audio_info *info)
{
	if (!info)
		return false;
	info->samples_per_sec = 48000;
	info->speakers = SPEAKERS_STEREO;
	return true;
}

int get_audio_channels(enum speaker_layout speakers)
{
	switch (speakers) {
	case SPEAKERS_MONO:
		return 1;
	case SPEAKERS_STEREO:
	default:
		return 2;
	}
}

/* ---------------------------------------------------------------------- */
/* dstr                                                                    */

static void dstr_reserve(struct dstr *dst, size_t extra)
{
	if (!dst)
		return;
	const size_t need = dst->len + extra + 1;
	if (dst->capacity >= need)
		return;
	size_t capacity = dst->capacity ? dst->capacity : 32;
	while (capacity < need)
		capacity *= 2;
	char *grown = realloc(dst->array, capacity);
	if (!grown)
		return;
	dst->array = grown;
	dst->capacity = capacity;
}

void dstr_copy(struct dstr *dst, const char *src)
{
	if (!dst)
		return;
	const char *text = src ? src : "";
	const size_t size = strlen(text);
	dst->len = 0;
	dstr_reserve(dst, size);
	if (!dst->array)
		return;
	memcpy(dst->array, text, size + 1);
	dst->len = size;
}

void dstr_cat_ch(struct dstr *dst, char ch)
{
	if (!dst)
		return;
	dstr_reserve(dst, 1);
	if (!dst->array)
		return;
	dst->array[dst->len++] = ch;
	dst->array[dst->len] = '\0';
}

void dstr_cat(struct dstr *dst, const char *src)
{
	if (!dst || !src)
		return;
	const size_t add = strlen(src);
	dstr_reserve(dst, add);
	if (!dst->array)
		return;
	memcpy(dst->array + dst->len, src, add + 1);
	dst->len += add;
}

/* ---------------------------------------------------------------------- */
/* obs_data                                                                */

enum stub_data_type {
	STUB_DATA_DOUBLE,
	STUB_DATA_INT,
	STUB_DATA_BOOL,
	STUB_DATA_STRING,
	STUB_DATA_OBJ,
	STUB_DATA_ARRAY,
};

struct obs_data_entry {
	char *key;
	enum stub_data_type type;
	union {
		double d;
		long long i;
		bool b;
		char *s;
		obs_data_t *obj;
		obs_data_array_t *arr;
	} value;
};

struct obs_data {
	int refs;
	struct obs_data_entry entries[64];
	size_t count;
};

struct obs_data_array {
	int refs;
	obs_data_t **items;
	size_t count;
	size_t cap;
};

static void data_retain(obs_data_t *data)
{
	if (data)
		data->refs++;
}

static void array_retain(obs_data_array_t *array)
{
	if (array)
		array->refs++;
}

static void array_release(obs_data_array_t *array);

static void data_destroy(obs_data_t *data)
{
	if (!data)
		return;
	for (size_t i = 0; i < data->count; i++) {
		struct obs_data_entry *entry = &data->entries[i];
		free(entry->key);
		switch (entry->type) {
		case STUB_DATA_STRING:
			free(entry->value.s);
			break;
		case STUB_DATA_OBJ:
			obs_data_release(entry->value.obj);
			break;
		case STUB_DATA_ARRAY:
			array_release(entry->value.arr);
			break;
		default:
			break;
		}
	}
	free(data);
}

void obs_data_release(obs_data_t *data)
{
	if (!data)
		return;
	if (--data->refs <= 0)
		data_destroy(data);
}

static void array_release(obs_data_array_t *array)
{
	if (!array)
		return;
	if (--array->refs > 0)
		return;
	for (size_t i = 0; i < array->count; i++)
		obs_data_release(array->items[i]);
	free(array->items);
	free(array);
}

void obs_data_array_release(obs_data_array_t *array)
{
	array_release(array);
}

obs_data_t *obs_data_create(void)
{
	obs_data_t *data = calloc(1, sizeof(*data));
	if (data)
		data->refs = 1;
	return data;
}

obs_data_array_t *obs_data_array_create(void)
{
	obs_data_array_t *array = calloc(1, sizeof(*array));
	if (array)
		array->refs = 1;
	return array;
}

static const struct obs_data_entry *data_find(const obs_data_t *data,
					      const char *key)
{
	if (!data || !key)
		return NULL;
	for (size_t i = 0; i < data->count; i++) {
		if (strcmp(data->entries[i].key, key) == 0)
			return &data->entries[i];
	}
	return NULL;
}

static void entry_clear(struct obs_data_entry *entry)
{
	free(entry->key);
	switch (entry->type) {
	case STUB_DATA_STRING:
		free(entry->value.s);
		break;
	case STUB_DATA_OBJ:
		obs_data_release(entry->value.obj);
		break;
	case STUB_DATA_ARRAY:
		array_release(entry->value.arr);
		break;
	default:
		break;
	}
	memset(entry, 0, sizeof(*entry));
}

static struct obs_data_entry *entry_ensure(obs_data_t *data, const char *key)
{
	if (!data || !key)
		return NULL;
	const struct obs_data_entry *found = data_find(data, key);
	if (found) {
		const struct obs_data_entry *base = data->entries;
		struct obs_data_entry *entry =
			&data->entries[(size_t)(found - base)];
		entry_clear(entry);
		entry->key = bstrdup(key);
		return entry->key ? entry : NULL;
	}
	if (data->count >= sizeof(data->entries) / sizeof(data->entries[0]))
		return NULL;
	struct obs_data_entry *entry = &data->entries[data->count++];
	memset(entry, 0, sizeof(*entry));
	entry->key = bstrdup(key);
	if (!entry->key) {
		data->count--;
		return NULL;
	}
	return entry;
}

void obs_data_set_double(obs_data_t *data, const char *key, double value)
{
	struct obs_data_entry *entry = entry_ensure(data, key);
	if (!entry)
		return;
	entry->type = STUB_DATA_DOUBLE;
	entry->value.d = value;
}

void obs_data_set_int(obs_data_t *data, const char *key, long long value)
{
	struct obs_data_entry *entry = entry_ensure(data, key);
	if (!entry)
		return;
	entry->type = STUB_DATA_INT;
	entry->value.i = value;
}

void obs_data_set_bool(obs_data_t *data, const char *key, bool value)
{
	struct obs_data_entry *entry = entry_ensure(data, key);
	if (!entry)
		return;
	entry->type = STUB_DATA_BOOL;
	entry->value.b = value;
}

void obs_data_set_string(obs_data_t *data, const char *key, const char *value)
{
	struct obs_data_entry *entry = entry_ensure(data, key);
	if (!entry)
		return;
	entry->value.s = bstrdup(value ? value : "");
	if (!entry->value.s)
		return;
	entry->type = STUB_DATA_STRING;
}

void obs_data_set_obj(obs_data_t *data, const char *key, obs_data_t *obj)
{
	struct obs_data_entry *entry = entry_ensure(data, key);
	if (!entry || !obj)
		return;
	data_retain(obj);
	entry->type = STUB_DATA_OBJ;
	entry->value.obj = obj;
}

void obs_data_set_array(obs_data_t *data, const char *key,
			obs_data_array_t *array)
{
	struct obs_data_entry *entry = entry_ensure(data, key);
	if (!entry || !array)
		return;
	array_retain(array);
	entry->type = STUB_DATA_ARRAY;
	entry->value.arr = array;
}

double obs_data_get_double(const obs_data_t *data, const char *key)
{
	const struct obs_data_entry *entry = data_find(data, key);
	return entry && entry->type == STUB_DATA_DOUBLE ? entry->value.d : 0.0;
}

long long obs_data_get_int(const obs_data_t *data, const char *key)
{
	const struct obs_data_entry *entry = data_find(data, key);
	return entry && entry->type == STUB_DATA_INT ? entry->value.i : 0;
}

bool obs_data_get_bool(const obs_data_t *data, const char *key)
{
	const struct obs_data_entry *entry = data_find(data, key);
	return entry && entry->type == STUB_DATA_BOOL ? entry->value.b : false;
}

const char *obs_data_get_string(const obs_data_t *data, const char *key)
{
	const struct obs_data_entry *entry = data_find(data, key);
	return entry && entry->type == STUB_DATA_STRING ? entry->value.s : "";
}

obs_data_t *obs_data_get_obj(const obs_data_t *data, const char *key)
{
	const struct obs_data_entry *entry = data_find(data, key);
	if (!entry || entry->type != STUB_DATA_OBJ)
		return NULL;
	data_retain(entry->value.obj);
	return entry->value.obj;
}

obs_data_array_t *obs_data_get_array(const obs_data_t *data, const char *key)
{
	const struct obs_data_entry *entry = data_find(data, key);
	if (!entry || entry->type != STUB_DATA_ARRAY)
		return NULL;
	array_retain(entry->value.arr);
	return entry->value.arr;
}

void obs_data_apply(obs_data_t *target, obs_data_t *apply)
{
	if (!target || !apply)
		return;
	for (size_t i = 0; i < apply->count; i++) {
		const struct obs_data_entry *source = &apply->entries[i];
		switch (source->type) {
		case STUB_DATA_DOUBLE:
			obs_data_set_double(target, source->key, source->value.d);
			break;
		case STUB_DATA_INT:
			obs_data_set_int(target, source->key, source->value.i);
			break;
		case STUB_DATA_BOOL:
			obs_data_set_bool(target, source->key, source->value.b);
			break;
		case STUB_DATA_STRING:
			obs_data_set_string(target, source->key, source->value.s);
			break;
		case STUB_DATA_OBJ: {
			const struct obs_data_entry *existing =
				data_find(target, source->key);
			if (existing && existing->type == STUB_DATA_OBJ) {
				obs_data_apply(existing->value.obj,
					       source->value.obj);
			} else {
				obs_data_set_obj(target, source->key,
						 source->value.obj);
			}
			break;
		}
		case STUB_DATA_ARRAY:
			obs_data_set_array(target, source->key,
					   source->value.arr);
			break;
		}
	}
}

void obs_data_array_push_back(obs_data_array_t *array, obs_data_t *item)
{
	if (!array || !item)
		return;
	if (array->count == array->cap) {
		const size_t cap = array->cap ? array->cap * 2 : 8;
		obs_data_t **grown = realloc(array->items,
					     cap * sizeof(*grown));
		if (!grown)
			return;
		array->items = grown;
		array->cap = cap;
	}
	data_retain(item);
	array->items[array->count++] = item;
}

size_t obs_data_array_count(const obs_data_array_t *array)
{
	return array ? array->count : 0;
}

obs_data_t *obs_data_array_item(const obs_data_array_t *array, size_t index)
{
	if (!array || index >= array->count)
		return NULL;
	data_retain(array->items[index]);
	return array->items[index];
}

/* In-memory stand-in for the profile JSON file: the settings round trip
 * exercises save_settings -> load_settings exactly as in OBS, including
 * obs_data_apply() and the retained/released arrays and objects. */
struct saved_file {
	char path[512];
	obs_data_t *data;
};

static struct saved_file g_saved_files[8];
static int g_saved_file_count;

bool obs_data_save_json_safe(obs_data_t *data, const char *path,
			     const char *temp_ext, const char *backup_ext)
{
	(void)temp_ext;
	(void)backup_ext;
	if (!data || !path || !*path)
		return false;
	for (int i = 0; i < g_saved_file_count; i++) {
		if (strcmp(g_saved_files[i].path, path) == 0) {
			data_retain(data);
			obs_data_release(g_saved_files[i].data);
			g_saved_files[i].data = data;
			return true;
		}
	}
	if (g_saved_file_count >= 8)
		return false;
	struct saved_file *slot = &g_saved_files[g_saved_file_count++];
	snprintf(slot->path, sizeof(slot->path), "%s", path);
	data_retain(data);
	slot->data = data;
	return true;
}

obs_data_t *obs_data_create_from_json_file_safe(const char *path,
						const char *backup_ext)
{
	(void)backup_ext;
	if (!path)
		return NULL;
	for (int i = 0; i < g_saved_file_count; i++) {
		if (strcmp(g_saved_files[i].path, path) == 0) {
			data_retain(g_saved_files[i].data);
			return g_saved_files[i].data;
		}
	}
	return NULL;
}

/* ---------------------------------------------------------------------- */
/* obs-frontend-api / config                                               */

static char g_monitoring_device[256] = "default";
static char g_profile_path[512];
static char g_output_mode[32];
static char g_adv_track_index[16];
static char g_adv_rec_tracks[16];
static char g_simple_rec_tracks[16];

config_t *obs_frontend_get_profile_config(void)
{
	static config_t config;
	snprintf(config.monitoring_device, sizeof(config.monitoring_device),
		 "%s", g_monitoring_device);
	snprintf(config.output_mode, sizeof(config.output_mode), "%s",
		 g_output_mode);
	snprintf(config.adv_track_index, sizeof(config.adv_track_index), "%s",
		 g_adv_track_index);
	snprintf(config.adv_rec_tracks, sizeof(config.adv_rec_tracks), "%s",
		 g_adv_rec_tracks);
	snprintf(config.simple_rec_tracks, sizeof(config.simple_rec_tracks), "%s",
		 g_simple_rec_tracks);
	return &config;
}

const char *config_get_string(config_t *config, const char *section,
			      const char *name)
{
	if (!config || !section || !name)
		return NULL;
	if (strcmp(section, "Audio") == 0 &&
	    strcmp(name, "MonitoringDeviceId") == 0)
		return config->monitoring_device;
	if (strcmp(section, "Output") == 0 && strcmp(name, "Mode") == 0)
		return config->output_mode[0] ? config->output_mode : NULL;
	if (strcmp(section, "AdvOut") == 0 &&
	    strcmp(name, "TrackIndex") == 0)
		return config->adv_track_index[0] ? config->adv_track_index
						 : NULL;
	if (strcmp(section, "AdvOut") == 0 &&
	    strcmp(name, "RecTracks") == 0)
		return config->adv_rec_tracks[0] ? config->adv_rec_tracks : NULL;
	if (strcmp(section, "SimpleOutput") == 0 &&
	    strcmp(name, "RecTracks") == 0)
		return config->simple_rec_tracks[0] ? config->simple_rec_tracks
						   : NULL;
	return NULL;
}

char *obs_frontend_get_current_profile_path(void)
{
	if (!g_profile_path[0])
		return NULL;
	return bstrdup(g_profile_path);
}

/* ---------------------------------------------------------------------- */
/* Sources                                                                 */

#define STUB_MAX_SOURCES 16
#define STUB_MAX_ENDPOINTS 8
#define STUB_MAX_FAIL_IDS 16
#define STUB_MAX_OUTPUTS 64

struct obs_source {
	int refs;
	bool is_private;
	char id[64];
	char name[128];
	char uuid[64];
	char device_id[256];
	float volume;
	uint32_t mixers;
	uint32_t output_flags;
	bool active;
	bool audio_active;
	bool monitoring;
	bool removed;
	struct signal_handler handler;
};

static obs_source_t *g_sources[STUB_MAX_SOURCES];
static int g_source_count;

static obs_source_t *source_alloc(const char *id, const char *name,
				  const char *uuid, const char *device_id,
				  uint32_t mixers, float volume,
				  uint32_t output_flags, bool active)
{
	obs_source_t *source = calloc(1, sizeof(*source));
	if (!source)
		return NULL;
	source->refs = 1;
	snprintf(source->id, sizeof(source->id), "%s", id ? id : "");
	snprintf(source->name, sizeof(source->name), "%s", name ? name : "");
	snprintf(source->uuid, sizeof(source->uuid), "%s",
		 uuid ? uuid : "");
	snprintf(source->device_id, sizeof(source->device_id), "%s",
		 device_id ? device_id : "");
	source->mixers = mixers;
	source->volume = volume;
	source->output_flags = output_flags;
	source->active = active;
	return source;
}

struct obs_source *obs_stub_add_source(const char *id, const char *name,
				       const char *uuid, const char *device_id,
				       uint32_t mixers, float volume,
				       uint32_t output_flags, bool active)
{
	if (g_source_count >= STUB_MAX_SOURCES)
		return NULL;
	obs_source_t *source = source_alloc(id, name, uuid, device_id, mixers,
					    volume, output_flags, active);
	if (!source)
		return NULL;
	g_sources[g_source_count++] = source;
	return source;
}

void obs_stub_remove_source(struct obs_source *source)
{
	if (!source)
		return;
	for (int i = 0; i < g_source_count; i++) {
		if (g_sources[i] == source) {
			g_sources[i] = g_sources[--g_source_count];
			break;
		}
	}
	source->refs = 1;
	obs_source_release(source);
}

float obs_stub_source_volume(const struct obs_source *source)
{
	return source ? source->volume : 0.0f;
}

obs_source_t *obs_source_create_private(const char *id, const char *name,
					obs_data_t *settings)
{
	(void)settings;
	obs_source_t *source = source_alloc(id, name, "", "", 0, 1.0f, 0,
					    false);
	if (source)
		source->is_private = true;
	return source;
}

void obs_source_release(obs_source_t *source)
{
	if (!source)
		return;
	if (--source->refs <= 0)
		free(source);
}

const char *obs_source_get_id(const obs_source_t *source)
{
	return source ? source->id : "";
}

const char *obs_source_get_name(const obs_source_t *source)
{
	return source ? source->name : "";
}

const char *obs_source_get_uuid(const obs_source_t *source)
{
	return source ? source->uuid : "";
}

uint32_t obs_source_get_output_flags(const obs_source_t *source)
{
	return source ? source->output_flags : 0;
}

uint32_t obs_source_get_audio_mixers(const obs_source_t *source)
{
	return source ? source->mixers : 0;
}

void obs_source_set_audio_mixers(obs_source_t *source, uint32_t mixers)
{
	if (source)
		source->mixers = mixers;
}

void obs_source_set_audio_active(obs_source_t *source, bool active)
{
	if (source)
		source->audio_active = active;
}

void obs_source_set_monitoring_enabled(obs_source_t *source, bool enabled)
{
	if (source)
		source->monitoring = enabled;
}

void obs_source_set_monitoring_type(obs_source_t *source, int type)
{
	if (source)
		source->monitoring = type == OBS_MONITORING_TYPE_MONITOR_ONLY;
}

bool obs_source_removed(const obs_source_t *source)
{
	return source ? source->removed : true;
}

bool obs_source_active(const obs_source_t *source)
{
	return source ? source->active : false;
}

float obs_source_get_volume(const obs_source_t *source)
{
	return source ? source->volume : 0.0f;
}

void obs_source_set_volume(obs_source_t *source, float volume)
{
	if (!source)
		return;
	source->volume = volume;
	if (!source->handler.count)
		return;
	/* Snapshot the handler list: a callback could in principle adapt it,
	 * and OBS emits "volume" synchronously for every listener. */
	struct signal_entry entries[8];
	const int count = source->handler.count;
	memcpy(entries, source->handler.entries, sizeof(entries));
	for (int i = 0; i < count; i++) {
		if (strcmp(entries[i].name, "volume") == 0 &&
		    entries[i].cb) {
			struct calldata cd;
			cd.source = source;
			cd.volume = volume;
			entries[i].cb(entries[i].param, &cd);
		}
	}
}

obs_data_t *obs_source_get_settings(const obs_source_t *source)
{
	obs_data_t *settings = obs_data_create();
	if (settings && source)
		obs_data_set_string(settings, "device_id",
				    source->device_id);
	return settings;
}

void obs_source_output_audio(obs_source_t *source,
			     const struct obs_source_audio *audio)
{
	(void)source;
	(void)audio;
}

obs_source_t *obs_get_source_by_name(const char *name)
{
	if (!name)
		return NULL;
	for (int i = 0; i < g_source_count; i++) {
		if (strcmp(g_sources[i]->name, name) == 0) {
			g_sources[i]->refs++;
			return g_sources[i];
		}
	}
	return NULL;
}

obs_source_t *obs_get_source_by_uuid(const char *uuid)
{
	if (!uuid)
		return NULL;
	for (int i = 0; i < g_source_count; i++) {
		if (strcmp(g_sources[i]->uuid, uuid) == 0) {
			g_sources[i]->refs++;
			return g_sources[i];
		}
	}
	return NULL;
}

void obs_enum_sources(bool (*cb)(void *data, obs_source_t *source),
		      void *data)
{
	if (!cb)
		return;
	for (int i = 0; i < g_source_count; i++) {
		if (!cb(data, g_sources[i]))
			break;
	}
}

signal_handler_t *obs_source_get_signal_handler(const obs_source_t *source)
{
	return source ? (signal_handler_t *)&source->handler : NULL;
}

void signal_handler_connect(signal_handler_t *handler, const char *signal,
			    signal_cb_t cb, void *param)
{
	if (!handler || !signal || !cb)
		return;
	if (handler->count >= 8)
		return;
	struct signal_entry *entry = &handler->entries[handler->count++];
	snprintf(entry->name, sizeof(entry->name), "%s", signal);
	entry->cb = cb;
	entry->param = param;
}

void signal_handler_disconnect(signal_handler_t *handler, const char *signal,
			       signal_cb_t cb, void *param)
{
	if (!handler || !signal || !cb)
		return;
	for (int i = 0; i < handler->count; i++) {
		struct signal_entry *entry = &handler->entries[i];
		if (strcmp(entry->name, signal) == 0 && entry->cb == cb &&
		    entry->param == param) {
			for (int j = i + 1; j < handler->count; j++)
				handler->entries[j - 1] =
					handler->entries[j];
			handler->count--;
			memset(&handler->entries[handler->count], 0,
			       sizeof(struct signal_entry));
			return;
		}
	}
}

/* Raw audio callbacks: stored per mix so the integration tests can feed a
 * cycle the way libobs does (one callback per mix, same timestamp). */
struct stub_raw_audio {
	bool used;
	void (*callback)(void *param, size_t mix_idx,
			 struct audio_data *data);
	void *param;
};

#define STUB_MAX_RAW_MIXES 8
static struct stub_raw_audio g_raw_audio[STUB_MAX_RAW_MIXES];

void obs_add_raw_audio_callback(
	size_t mix_idx, const struct audio_convert_info *info,
	void (*callback)(void *param, size_t mix_idx, struct audio_data *data),
	void *param)
{
	(void)info;
	if (mix_idx >= STUB_MAX_RAW_MIXES || !callback)
		return;
	g_raw_audio[mix_idx].used = true;
	g_raw_audio[mix_idx].callback = callback;
	g_raw_audio[mix_idx].param = param;
}

void obs_remove_raw_audio_callback(
	size_t mix_idx,
	void (*callback)(void *param, size_t mix_idx, struct audio_data *data),
	void *param)
{
	if (mix_idx >= STUB_MAX_RAW_MIXES)
		return;
	if (g_raw_audio[mix_idx].callback == callback &&
	    g_raw_audio[mix_idx].param == param) {
		g_raw_audio[mix_idx].used = false;
		g_raw_audio[mix_idx].callback = NULL;
		g_raw_audio[mix_idx].param = NULL;
	}
}

bool obs_stub_feed_mix_block(size_t mix_idx, float *planar, int channels,
			     uint32_t frames, uint64_t timestamp)
{
	if (mix_idx >= STUB_MAX_RAW_MIXES || !g_raw_audio[mix_idx].used)
		return false;
	if (channels < 1)
		channels = 1;
	if (channels > MAX_AV_PLANES)
		channels = MAX_AV_PLANES;

	struct audio_data ad;
	memset(&ad, 0, sizeof(ad));
	for (int c = 0; c < channels; c++)
		ad.data[c] = planar ? (uint8_t *)(planar + (size_t)c * frames)
				    : NULL;
	ad.frames = frames;
	ad.timestamp = timestamp;

	g_raw_audio[mix_idx].callback(g_raw_audio[mix_idx].param, mix_idx, &ad);
	return true;
}

/* ---------------------------------------------------------------------- */
/* Audio devices                                                           */

struct stub_endpoint {
	char name[128];
	char id[256];
};

static struct stub_endpoint g_endpoints[STUB_MAX_ENDPOINTS];
static int g_endpoint_count;
static char g_default_output_id[256];

void obs_stub_add_endpoint(const char *name, const char *id)
{
	if (g_endpoint_count >= STUB_MAX_ENDPOINTS || !id)
		return;
	struct stub_endpoint *endpoint = &g_endpoints[g_endpoint_count++];
	snprintf(endpoint->name, sizeof(endpoint->name), "%s",
		 name ? name : id);
	snprintf(endpoint->id, sizeof(endpoint->id), "%s", id);
}

bool obs_enum_audio_monitoring_devices(obs_enum_audio_devices_cb cb,
				       void *data)
{
	if (!cb)
		return false;
	for (int i = 0; i < g_endpoint_count; i++) {
		if (!cb(data, g_endpoints[i].name, g_endpoints[i].id))
			break;
	}
	return true;
}

void obs_stub_set_default_output_id(const char *id)
{
	snprintf(g_default_output_id, sizeof(g_default_output_id), "%s",
		 id ? id : "");
}

void obs_stub_set_monitoring_device(const char *id)
{
	snprintf(g_monitoring_device, sizeof(g_monitoring_device), "%s",
		 id ? id : "");
}

/* ---------------------------------------------------------------------- */
/* Device outputs (stand-ins for the selected backend)                     */

struct master_mix_output {
	char device[256];
	bool lost;
};

static struct master_mix_output *g_outputs[STUB_MAX_OUTPUTS];
static int g_output_count;
static int g_outputs_created;
static int g_outputs_destroyed;

static char g_fail_ids[STUB_MAX_FAIL_IDS][256];
static int g_fail_count;

void obs_stub_fail_output(const char *device_id, bool fail)
{
	if (!device_id)
		return;
	for (int i = 0; i < g_fail_count; i++) {
		if (strcmp(g_fail_ids[i], device_id) == 0) {
			if (!fail) {
				for (int j = i + 1; j < g_fail_count; j++)
					memcpy(g_fail_ids[j - 1],
					       g_fail_ids[j],
					       sizeof(g_fail_ids[0]));
				g_fail_count--;
			}
			return;
		}
	}
	if (fail && g_fail_count < STUB_MAX_FAIL_IDS) {
		snprintf(g_fail_ids[g_fail_count++],
			 sizeof(g_fail_ids[0]), "%s", device_id);
	}
}

static bool output_fails(const char *device_id)
{
	for (int i = 0; i < g_fail_count; i++) {
		if (strcmp(g_fail_ids[i], device_id) == 0)
			return true;
	}
	return false;
}

struct master_mix_output *master_mix_output_create(const char *device_id)
{
	if (!device_id)
		return NULL;
	if (output_fails(device_id))
		return NULL;
	if (g_output_count >= STUB_MAX_OUTPUTS)
		return NULL;
	struct master_mix_output *output = calloc(1, sizeof(*output));
	if (!output)
		return NULL;
	snprintf(output->device, sizeof(output->device), "%s", device_id);
	g_outputs[g_output_count++] = output;
	g_outputs_created++;
	return output;
}

void master_mix_output_destroy(struct master_mix_output *output)
{
	if (!output)
		return;
	for (int i = 0; i < g_output_count; i++) {
		if (g_outputs[i] == output) {
			g_outputs[i] = g_outputs[--g_output_count];
			break;
		}
	}
	g_outputs_destroyed++;
	free(output);
}

void master_mix_output_audio(struct master_mix_output *output,
			     struct obs_audio_data *audio)
{
	(void)output;
	(void)audio;
}

const char *master_mix_output_get_device_id(
	const struct master_mix_output *output)
{
	return output ? output->device : "";
}

bool master_mix_output_lost(const struct master_mix_output *output)
{
	return output ? output->lost : false;
}

char *master_mix_default_output_device_id(void)
{
	if (!g_default_output_id[0])
		return NULL;
	return bstrdup(g_default_output_id);
}

void obs_stub_mark_output_lost(const char *device_id)
{
	if (!device_id)
		return;
	for (int i = 0; i < g_output_count; i++) {
		if (strcmp(g_outputs[i]->device, device_id) == 0)
			g_outputs[i]->lost = true;
	}
}

int obs_stub_live_outputs(void)
{
	return g_output_count;
}

int obs_stub_outputs_created(void)
{
	return g_outputs_created;
}

int obs_stub_outputs_destroyed(void)
{
	return g_outputs_destroyed;
}

/* ---------------------------------------------------------------------- */
/* Test control                                                            */

void obs_stub_set_profile_path(const char *path)
{
	snprintf(g_profile_path, sizeof(g_profile_path), "%s",
		 path ? path : "");
}

void obs_stub_set_basic_config(const char *mode, const char *adv_track_index,
			       const char *adv_rec_tracks,
			       const char *simple_rec_tracks)
{
	snprintf(g_output_mode, sizeof(g_output_mode), "%s",
		 mode ? mode : "");
	snprintf(g_adv_track_index, sizeof(g_adv_track_index), "%s",
		 adv_track_index ? adv_track_index : "");
	snprintf(g_adv_rec_tracks, sizeof(g_adv_rec_tracks), "%s",
		 adv_rec_tracks ? adv_rec_tracks : "");
	snprintf(g_simple_rec_tracks, sizeof(g_simple_rec_tracks), "%s",
		 simple_rec_tracks ? simple_rec_tracks : "");
}

void obs_stub_set_time_ns(uint64_t ns)
{
	g_time_ns = ns;
}

void obs_stub_advance_time_ns(uint64_t delta)
{
	g_time_ns += delta;
}

struct obs_data *obs_stub_saved_data(const char *profile_dir)
{
	char path[512];
	snprintf(path, sizeof(path), "%s/master-audio-mix.json",
		 profile_dir ? profile_dir : "");
	for (int i = 0; i < g_saved_file_count; i++) {
		if (strcmp(g_saved_files[i].path, path) == 0)
			return g_saved_files[i].data;
	}
	return NULL;
}

void obs_stub_clear_saved_data(void)
{
	for (int i = 0; i < g_saved_file_count; i++)
		obs_data_release(g_saved_files[i].data);
	g_saved_file_count = 0;
}

void obs_stub_reset(void)
{
	for (int i = 0; i < g_source_count; i++) {
		g_sources[i]->refs = 1;
		obs_source_release(g_sources[i]);
	}
	g_source_count = 0;
	g_endpoint_count = 0;
	g_default_output_id[0] = '\0';
	g_monitoring_device[0] = '\0';
	snprintf(g_monitoring_device, sizeof(g_monitoring_device), "default");
	g_output_mode[0] = '\0';
	g_adv_track_index[0] = '\0';
	g_adv_rec_tracks[0] = '\0';
	g_simple_rec_tracks[0] = '\0';
	g_profile_path[0] = '\0';
	g_time_ns = 1000000000000ULL;
	g_fail_count = 0;
	g_outputs_created = 0;
	g_outputs_destroyed = 0;
	/* Tests shut the mixer down first, so no output is live here. */
	g_output_count = 0;
	memset(g_raw_audio, 0, sizeof(g_raw_audio));
	obs_stub_clear_saved_data();
}
