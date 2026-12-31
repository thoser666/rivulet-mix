/*
 * Minimal OBS API stubs for the master-mix integration tests.
 *
 * Only the surface master-mix.c touches is declared here. The types and
 * functions are deliberately small C11 with no libobs or Qt dependency, so
 * the integration test target builds on every machine like the other unit
 * tests.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define LOG_ERROR 1
#define LOG_WARNING 2
#define LOG_INFO 3
#define LOG_DEBUG 4

#define UNUSED_PARAMETER(x) ((void)(x))

#define OBS_SOURCE_AUDIO (1u << 1)
#define OBS_MONITORING_TYPE_NONE 0
#define OBS_MONITORING_TYPE_MONITOR_ONLY 1
#define AUDIO_OUTPUT_FRAMES 1024
#define MAX_AUDIO_CHANNELS 8
#define MAX_AV_PLANES 8
#define LIBOBS_API_MAJOR_VER 33

typedef struct obs_data obs_data_t;
typedef struct obs_data_array obs_data_array_t;
typedef struct obs_source obs_source_t;
typedef struct signal_handler signal_handler_t;
typedef struct config_s config_t;

enum speaker_layout {
	SPEAKERS_UNKNOWN = 0,
	SPEAKERS_MONO,
	SPEAKERS_STEREO,
};

enum audio_format {
	AUDIO_FORMAT_UNKNOWN = 0,
	AUDIO_FORMAT_FLOAT_PLANAR,
	AUDIO_FORMAT_FLOAT,
};

struct audio_data {
	uint8_t *data[MAX_AV_PLANES];
	uint32_t frames;
	uint64_t timestamp;
};

struct obs_audio_data {
	uint8_t *data[MAX_AV_PLANES];
	uint32_t frames;
	uint64_t timestamp;
};

struct obs_source_audio {
	const uint8_t *data[MAX_AV_PLANES];
	uint32_t frames;
	enum speaker_layout speakers;
	enum audio_format format;
	uint32_t samples_per_sec;
	uint64_t timestamp;
};

struct audio_convert_info {
	uint32_t samples_per_sec;
	enum audio_format format;
	enum speaker_layout speakers;
	bool allow_clipping;
};

struct obs_audio_info {
	uint32_t samples_per_sec;
	enum speaker_layout speakers;
};

struct calldata {
	obs_source_t *source;
	float volume;
};
typedef struct calldata calldata_t;

struct dstr {
	char *array;
	size_t len;
	size_t capacity;
};

struct config_s {
	char monitoring_device[256];
	char output_mode[32];
	char adv_track_index[16];
	char adv_rec_tracks[16];
	char simple_rec_tracks[16];
};

typedef void (*signal_cb_t)(void *param, calldata_t *cd);

struct signal_entry {
	char name[32];
	signal_cb_t cb;
	void *param;
};

struct signal_handler {
	struct signal_entry entries[8];
	int count;
};

/* obs-module / libobs core */
void *bzalloc(size_t size);
char *bstrdup(const char *s);
void bfree(void *ptr);
void blog(int level, const char *format, ...);
const char *obs_module_text(const char *key);
uint64_t os_gettime_ns(void);
bool obs_get_audio_info(struct obs_audio_info *info);
int get_audio_channels(enum speaker_layout speakers);

static inline bool close_float(float a, float b, float eps)
{
	const float diff = a > b ? a - b : b - a;
	return diff <= eps;
}

/* obs-frontend-api / config */
config_t *obs_frontend_get_profile_config(void);
char *obs_frontend_get_current_profile_path(void);
const char *config_get_string(config_t *config, const char *section,
			      const char *name);

/* callback/calldata */
static inline void *calldata_ptr(const calldata_t *cd, const char *name)
{
	UNUSED_PARAMETER(name);
	return cd ? (void *)cd->source : NULL;
}

static inline double calldata_float(const calldata_t *cd, const char *name)
{
	UNUSED_PARAMETER(name);
	return cd ? (double)cd->volume : 0.0;
}

/* signal handlers */
signal_handler_t *obs_source_get_signal_handler(const obs_source_t *source);
void signal_handler_connect(signal_handler_t *handler, const char *signal,
			    signal_cb_t cb, void *param);
void signal_handler_disconnect(signal_handler_t *handler, const char *signal,
			       signal_cb_t cb, void *param);

/* sources */
obs_source_t *obs_source_create_private(const char *id, const char *name,
					obs_data_t *settings);
void obs_source_release(obs_source_t *source);
const char *obs_source_get_id(const obs_source_t *source);
const char *obs_source_get_name(const obs_source_t *source);
const char *obs_source_get_uuid(const obs_source_t *source);
uint32_t obs_source_get_output_flags(const obs_source_t *source);
uint32_t obs_source_get_audio_mixers(const obs_source_t *source);
void obs_source_set_audio_mixers(obs_source_t *source, uint32_t mixers);
void obs_source_set_audio_active(obs_source_t *source, bool active);
void obs_source_set_monitoring_enabled(obs_source_t *source, bool enabled);
void obs_source_set_monitoring_type(obs_source_t *source, int type);
bool obs_source_removed(const obs_source_t *source);
bool obs_source_active(const obs_source_t *source);
float obs_source_get_volume(const obs_source_t *source);
void obs_source_set_volume(obs_source_t *source, float volume);
obs_data_t *obs_source_get_settings(const obs_source_t *source);
void obs_source_output_audio(obs_source_t *source,
			     const struct obs_source_audio *audio);
obs_source_t *obs_get_source_by_name(const char *name);
obs_source_t *obs_get_source_by_uuid(const char *uuid);
void obs_enum_sources(bool (*cb)(void *data, obs_source_t *source),
		      void *data);
void obs_add_raw_audio_callback(
	size_t mix_idx, const struct audio_convert_info *info,
	void (*callback)(void *param, size_t mix_idx, struct audio_data *data),
	void *param);
void obs_remove_raw_audio_callback(
	size_t mix_idx,
	void (*callback)(void *param, size_t mix_idx, struct audio_data *data),
	void *param);

/* audio device list */
typedef bool (*obs_enum_audio_devices_cb)(void *data, const char *name,
					  const char *id);
bool obs_enum_audio_monitoring_devices(obs_enum_audio_devices_cb cb,
				       void *data);

/* obs_data */
obs_data_t *obs_data_create(void);
void obs_data_release(obs_data_t *data);
void obs_data_apply(obs_data_t *target, obs_data_t *apply);
void obs_data_set_double(obs_data_t *data, const char *key, double value);
void obs_data_set_int(obs_data_t *data, const char *key, long long value);
void obs_data_set_bool(obs_data_t *data, const char *key, bool value);
void obs_data_set_string(obs_data_t *data, const char *key, const char *value);
void obs_data_set_obj(obs_data_t *data, const char *key, obs_data_t *obj);
void obs_data_set_array(obs_data_t *data, const char *key,
			obs_data_array_t *array);
double obs_data_get_double(const obs_data_t *data, const char *key);
long long obs_data_get_int(const obs_data_t *data, const char *key);
bool obs_data_get_bool(const obs_data_t *data, const char *key);
const char *obs_data_get_string(const obs_data_t *data, const char *key);
obs_data_t *obs_data_get_obj(const obs_data_t *data, const char *key);
obs_data_array_t *obs_data_get_array(const obs_data_t *data, const char *key);
obs_data_array_t *obs_data_array_create(void);
void obs_data_array_release(obs_data_array_t *array);
void obs_data_array_push_back(obs_data_array_t *array, obs_data_t *item);
size_t obs_data_array_count(const obs_data_array_t *array);
obs_data_t *obs_data_array_item(const obs_data_array_t *array, size_t index);
bool obs_data_save_json_safe(obs_data_t *data, const char *path,
			     const char *temp_ext, const char *backup_ext);
obs_data_t *obs_data_create_from_json_file_safe(const char *path,
						const char *backup_ext);

/* util/dstr */
void dstr_copy(struct dstr *dst, const char *src);
void dstr_cat_ch(struct dstr *dst, char ch);
void dstr_cat(struct dstr *dst, const char *src);
