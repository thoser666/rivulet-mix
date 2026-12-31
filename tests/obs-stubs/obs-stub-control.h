/*
 * Test control surface for the OBS API stubs used by the master-mix
 * integration tests.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

struct obs_source;
struct obs_data;

void obs_stub_reset(void);

void obs_stub_set_profile_path(const char *path);
void obs_stub_set_time_ns(uint64_t ns);
void obs_stub_advance_time_ns(uint64_t delta);

void obs_stub_add_endpoint(const char *name, const char *id);
void obs_stub_set_default_output_id(const char *id);
void obs_stub_set_monitoring_device(const char *id);
/* OBS profile config keys the stream mix guard reads: output mode, advanced
 * stream track index, advanced recording track mask and simple recording
 * track mask. NULL or "" removes a key. */
void obs_stub_set_basic_config(const char *mode, const char *adv_track_index,
			       const char *adv_rec_tracks,
			       const char *simple_rec_tracks);

struct obs_source *obs_stub_add_source(const char *id, const char *name,
				       const char *uuid, const char *device_id,
				       uint32_t mixers, float volume,
				       uint32_t output_flags, bool active);
void obs_stub_remove_source(struct obs_source *source);
float obs_stub_source_volume(const struct obs_source *source);

void obs_stub_fail_output(const char *device_id, bool fail);
void obs_stub_mark_output_lost(const char *device_id);
int obs_stub_live_outputs(void);
int obs_stub_outputs_created(void);
int obs_stub_outputs_destroyed(void);

/* Delivers one audio block to the raw audio callback registered for
 * @p mix_idx, as libobs does for one audio cycle. @p planar is a planar
 * float buffer with @p channels planes of @p frames samples, or NULL for
 * silence. Returns false when no callback is registered for that mix. */
bool obs_stub_feed_mix_block(size_t mix_idx, float *planar, int channels,
			     uint32_t frames, uint64_t timestamp);

struct obs_data *obs_stub_saved_data(const char *profile_dir);
void obs_stub_clear_saved_data(void);
