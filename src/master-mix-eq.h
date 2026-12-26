/*
 * Master Audio Mix plugin for OBS Studio - parametric master-bus EQ
 *
 * Pure signal-processing helper, kept free of OBS dependencies so it can be
 * unit-tested standalone.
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

#ifdef __cplusplus
extern "C" {
#endif

/** Five fixed bands: low shelf, three bells, high shelf. */
#define MASTER_MIX_EQ_BANDS 5

/** Largest channel count OBS' audio output can deliver (7.1). */
#define MASTER_MIX_EQ_MAX_CHANNELS 8

#define MASTER_MIX_EQ_FREQ_MIN 20.0f
#define MASTER_MIX_EQ_FREQ_MAX 20000.0f
#define MASTER_MIX_EQ_GAIN_MIN_DB (-12.0f)
#define MASTER_MIX_EQ_GAIN_MAX_DB 12.0f
/** Q of a bell band. */
#define MASTER_MIX_EQ_Q_MIN 0.1f
#define MASTER_MIX_EQ_Q_MAX 10.0f
/** Shelf slope (stored in the same field as the bell Q). */
#define MASTER_MIX_EQ_SLOPE_MIN 0.1f
#define MASTER_MIX_EQ_SLOPE_MAX 1.0f
/** Default shelf slope and default bell Q. */
#define MASTER_MIX_EQ_DEFAULT_SLOPE 0.70710678f
#define MASTER_MIX_EQ_DEFAULT_Q 1.0f

enum master_mix_eq_band_type {
	MASTER_MIX_EQ_LOW_SHELF = 0,
	MASTER_MIX_EQ_BELL,
	MASTER_MIX_EQ_HIGH_SHELF,
};

/** One band as the user sets it. @p q is the Q of a bell (0.1..10) and the
 *  slope of a shelf (0.1..1.0). */
struct master_mix_eq_band_params {
	bool enabled;
	float frequency_hz;
	float gain_db;
	float q;
};

/** The fixed type of band @p band (0..MASTER_MIX_EQ_BANDS-1). */
enum master_mix_eq_band_type master_mix_eq_band_get_type(int band);

/** Default parameters of band @p band: enabled, flat (0 dB) and at its
 *  default frequency (100 Hz low shelf, 250 Hz / 1 kHz / 4 kHz bells, 8 kHz
 *  high shelf). Out-of-range band numbers return a neutral bell. */
struct master_mix_eq_band_params master_mix_eq_band_default(int band);

/** Clamps @p band_params into its valid range; NaN falls back to the band's
 *  default value. NULL is a no-op. */
void master_mix_eq_band_sanitize(int band,
				 struct master_mix_eq_band_params *band_params);

/** EQ state. Owned by the audio thread after init; the parameters live in the
 *  struct as well so the stage can be re-initialised from the UI thread
 *  between blocks. A disabled band or a band at 0 dB is skipped in
 *  master_mix_eq_process(), so a flat or disabled EQ changes no sample. */
struct master_mix_eq {
	struct master_mix_eq_band_params params[MASTER_MIX_EQ_BANDS];
	double b0[MASTER_MIX_EQ_BANDS];
	double b1[MASTER_MIX_EQ_BANDS];
	double b2[MASTER_MIX_EQ_BANDS];
	double a1[MASTER_MIX_EQ_BANDS];
	double a2[MASTER_MIX_EQ_BANDS];
	double z1[MASTER_MIX_EQ_BANDS][MASTER_MIX_EQ_MAX_CHANNELS];
	double z2[MASTER_MIX_EQ_BANDS][MASTER_MIX_EQ_MAX_CHANNELS];
	unsigned sample_rate;
};

/** Prepares the EQ from @p bands (MASTER_MIX_EQ_BANDS entries; NULL uses the
 *  defaults). Every band is sanitised, the biquad coefficients are derived
 *  for @p sample_rate (0 means 48000; frequencies above 0.49 * sample_rate are
 *  clamped below Nyquist) and the filter state is cleared. */
void master_mix_eq_init(struct master_mix_eq *eq,
			const struct master_mix_eq_band_params *bands,
			unsigned sample_rate);

/** Clears the filter state (all delays to zero). NULL safe. */
void master_mix_eq_reset(struct master_mix_eq *eq);

/** Filters @p bus in place (planar float, channel c at bus[c*frames+f]).
 *  Every channel uses the same coefficients (stereo-linked), and every
 *  channel keeps its own filter state. Bands that are disabled or at 0 dB are
 *  skipped, so a flat setting leaves the buffer bit-identical. NULL safe;
 *  channels above MASTER_MIX_EQ_MAX_CHANNELS are left untouched. */
void master_mix_eq_process(struct master_mix_eq *eq, float *bus, int channels,
			   size_t frames);

#ifdef __cplusplus
}
#endif
