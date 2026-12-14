/*
 * echo-scan - find a late copy of the audio in a recording.
 *
 * The monitor path can put the master bus into the mix a second time (monitoring
 * to the device that OBS records as Desktop Audio closes a loop). The result is
 * audible as reverb, but "there is a reverb" is not a measurement. This tool
 * measures it: it takes a recording, correlates the signal with itself over a
 * lag range of 10-200 ms, and reports the strongest lag.
 *
 * A clean recording scores near 0 at every non-zero lag. The score of a copy of
 * gain g is g / (1 + g^2): 0.50 at the same level, 0.40 at -6 dB, 0.24 at
 * -12 dB. Both signals are in the normalisation, so 0.50 is the ceiling for a
 * single copy and not a failure of the detector.

 * The score alone cannot decide: material repeats itself. A bass note, a
 * chord, a kick drum - each has a period inside the lag range. The scan
 * therefore correlates the first difference, which a delayed copy survives
 * (the filter is linear) while a steady tone loses its energy, and the lag
 * floor is 10 ms.

 * The verdict also needs the same lag in most windows: one fixed delay is a
 * loop that feeds the mix twice, lags that jump from window to window are the
 * material repeating. Both conditions together keep music from failing.

 * Measured on this machine, mono 48 kHz: 40 passages of a 119 minute music
 * recording score 0.19 or less (one passage 0.67 at a lag 1 of 8 windows
 * shares), 68 s of speech 0.05, 30 s of loud drums 0.02 - against 0.74 at
 * 18 ms before the first difference was applied. The default threshold is
 * 0.50, a copy at the same level.

 * What that costs: a copy at -6 dB scores 0.33 to 0.42, so the default misses
 * it. To find it, record the same material once with monitoring and once
 * without, and let --compare ask the second recording for the delay the first
 * one shows: the loop adds a copy the other recording does not have.
 *
 * What the tool looks for is the monitoring loop of the plugin: monitoring plays
 * the bus on the monitoring device, Desktop Audio records that device, and the
 * bus is summed into itself again after the loop delay. That is not one copy
 * but a chain of decaying copies, and the correlation peak is still at the loop
 * delay - the self-test covers that shape as well as a single copy.
 *
 * It reads what OBS can write without a second tool: WAV, 16-bit PCM or 32-bit
 * float, any sample rate, mono or stereo (channel 0 is analysed). A recording in
 * MKV/MP4 has to be turned into WAV first:
 *
 *   ffmpeg -i recording.mkv -ac 1 -ar 48000 recording.wav
 *   build/echo-scan recording.wav
 *
 * Usage:
 *   echo-scan [--threshold <0..1>] [--min-lag-ms <n>] [--max-lag-ms <n>] <file.wav>
 *   echo-scan [--threshold <0..1>] --compare <with-monitoring.wav> <without.wav>
 *   echo-scan --selftest
 *
 * Exit status: 0 no late copy, 1 late copy found, 2 bad input - so a script can
 * use it as a test. --compare exits 1 when the with-monitoring recording holds
 * a delay an otherwise identical recording without monitoring does not. The self-test needs no audio file: it generates its own
 * signals, writes them as WAV and scans them, so the detector is covered in CI
 * where no OBS and no recording exist.
 *
 * It is built with the unit tests and ships on its own with every release, so a
 * user does not have to compile it. It depends on nothing but the C standard
 * library.
 */
/* MSVC calls fopen and friends deprecated (C4996) and the build treats a
 * warning as an error; the standard functions are what this tool wants. */
#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS
#endif

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define PI 3.14159265358979323846

/* What a recording can contain. More channels are possible in WAV; the scan
 * only needs one, so the rest are skipped. */
#define WAV_MAX_CHANNELS 8u

/* One window is half a second: long enough for a 200 ms lag to leave signal in
 * the overlap, short enough that two windows cost a fraction of a second. */
#define WINDOW_SECONDS 0.5

/* Up to eight windows of half a second each, one from every equal slice of the
 * recording. One window cannot show that a delay repeats. */
#define WINDOWS_MAX 8u

/* A monitoring loop is a buffer or more, never 2 ms. Below about 10 ms the
 * material itself correlates: bass-heavy music scored 0.4 to 0.6 there in
 * every passage of the recording this was calibrated on. */
#define LAG_MIN_MS 10.0
#define LAG_MAX_MS 200.0

/* Measured, not guessed: 40 passages of a 119 minute music recording peak at
 * 0.10 to 0.47 with the 10 ms floor. A copy at the same level scores 0.50, a
 * loop at 0.9 gain 0.81, a -6 dB copy 0.40 - inside the music range, so a
 * quiet copy needs --threshold and a recording without monitoring to compare
 * against. */
#define DEFAULT_THRESHOLD 0.50


/* A recording shorter than this cannot hold a window plus a lag. */
#define MIN_FRAMES 4096u

struct wav {
	double *samples; /* channel 0 only */
	size_t frames;
	unsigned channels;
	unsigned rate;
};

struct scan_result {
	double score;      /* normalised correlation at the best lag, 0..1 */
	double lag_ms;
	double analysed_s; /* sum of the analysed windows */
	size_t lag;        /* the same delay in frames */
	unsigned windows;
	unsigned agreeing; /* windows that show that delay on their own */
};

static uint16_t le16(const unsigned char *p)
{
	return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t le32(const unsigned char *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
	       ((uint32_t)p[3] << 24);
}

static void put16(unsigned char *p, uint16_t v)
{
	p[0] = (unsigned char)(v & 0xFFu);
	p[1] = (unsigned char)((v >> 8) & 0xFFu);
}

static void put32(unsigned char *p, uint32_t v)
{
	p[0] = (unsigned char)(v & 0xFFu);
	p[1] = (unsigned char)((v >> 8) & 0xFFu);
	p[2] = (unsigned char)((v >> 16) & 0xFFu);
	p[3] = (unsigned char)((v >> 24) & 0xFFu);
}

static bool read_file(const char *path, unsigned char **data, size_t *size)
{
	FILE *file = fopen(path, "rb");
	long length;
	unsigned char *buffer;

	if (!file) {
		printf("error: cannot open '%s'\n", path);
		return false;
	}
	if (fseek(file, 0, SEEK_END) != 0) {
		fclose(file);
		printf("error: cannot seek in '%s'\n", path);
		return false;
	}
	length = ftell(file);
	if (length < 0) {
		fclose(file);
		printf("error: cannot size '%s'\n", path);
		return false;
	}
	rewind(file);
	buffer = (unsigned char *)malloc((size_t)length);
	if (!buffer) {
		fclose(file);
		printf("error: out of memory for '%s'\n", path);
		return false;
	}
	if (fread(buffer, 1, (size_t)length, file) != (size_t)length) {
		free(buffer);
		fclose(file);
		printf("error: cannot read '%s'\n", path);
		return false;
	}
	fclose(file);
	*data = buffer;
	*size = (size_t)length;
	return true;
}

/*
 * Reads one channel of a WAV file. Accepted: RIFF/WAVE, PCM 16-bit or IEEE
 * float 32-bit, also through WAVE_FORMAT_EXTENSIBLE, which OBS writes for
 * multichannel float files.
 */
static bool wav_load(const char *path, struct wav *out)
{
	unsigned char *buffer = NULL;
	size_t size = 0;
	size_t pos = 12;
	size_t data_off = 0;
	size_t data_len = 0;
	unsigned format = 0;
	unsigned channels = 0;
	unsigned rate = 0;
	unsigned bits = 0;
	unsigned frame_bytes;
	size_t frames;
	double *samples;
	size_t i;
	bool have_fmt = false;

	memset(out, 0, sizeof(*out));
	if (!read_file(path, &buffer, &size))
		return false;

	if (size < 12 || memcmp(buffer, "RIFF", 4) != 0 ||
	    memcmp(buffer + 8, "WAVE", 4) != 0) {
		printf("error: '%s' is not a RIFF/WAVE file\n", path);
		free(buffer);
		return false;
	}

	while (pos + 8 <= size) {
		const unsigned char *id = buffer + pos;
		size_t len = le32(buffer + pos + 4);
		size_t body = pos + 8;

		if (len > size - body)
			len = size - body; /* truncated last chunk */

		if (memcmp(id, "fmt ", 4) == 0 && len >= 16) {
			const unsigned char *p = buffer + body;
			format = le16(p);
			channels = le16(p + 2);
			rate = le32(p + 4);
			bits = le16(p + 14);
			/* WAVE_FORMAT_EXTENSIBLE: the real format is the first two
			 * bytes of the sub-format GUID, 24 bytes into the chunk. */
			if (format == 0xFFFEu && len >= 40)
				format = le16(p + 24);
			have_fmt = true;
		} else if (memcmp(id, "data", 4) == 0) {
			data_off = body;
			data_len = len;
		}
		pos = body + len + (len & 1u);
	}

	if (!have_fmt || data_len == 0) {
		printf("error: '%s' has no fmt or no data chunk\n", path);
		free(buffer);
		return false;
	}
	if (channels == 0 || channels > WAV_MAX_CHANNELS) {
		printf("error: '%s' has %u channels, expected 1-%u\n", path,
		       channels, WAV_MAX_CHANNELS);
		free(buffer);
		return false;
	}
	if (!((format == 1u && bits == 16u) || (format == 3u && bits == 32u))) {
		printf("error: '%s' is format %u with %u bits; only 16-bit PCM "
		       "and 32-bit float are read\n",
		       path, format, bits);
		free(buffer);
		return false;
	}

	frame_bytes = channels * (bits / 8u);
	frames = data_len / frame_bytes;
	samples = (double *)malloc(frames * sizeof(double));
	if (!samples) {
		printf("error: out of memory for %zu frames\n", frames);
		free(buffer);
		return false;
	}

	for (i = 0; i < frames; i++) {
		const unsigned char *p = buffer + data_off + i * frame_bytes;
		if (format == 1u) {
			samples[i] = (double)(int16_t)le16(p) / 32768.0;
		} else {
			/* WAV floats are little-endian; this build only reads
			 * little-endian hosts, which is where it runs. */
			union {
				uint32_t u;
				float f;
			} value;
			value.u = le32(p);
			samples[i] = (double)value.f;
		}
	}

	free(buffer);
	out->samples = samples;
	out->frames = frames;
	out->channels = channels;
	out->rate = rate;
	return true;
}

static void wav_free(struct wav *w)
{
	free(w->samples);
	memset(w, 0, sizeof(*w));
}

/* Writes one channel as WAV, duplicating it when channels > 1. Only the
 * self-test uses this. */
static bool wav_write(const char *path, const double *samples, size_t frames,
		      unsigned rate, unsigned channels, bool float32)
{
	const unsigned bits = float32 ? 32u : 16u;
	const unsigned frame_bytes = channels * (bits / 8u);
	const size_t data_len = frames * frame_bytes;
	unsigned char header[44];
	unsigned char *data;
	FILE *file;
	size_t i;
	unsigned c;
	bool ok;

	memset(header, 0, sizeof(header));
	memcpy(header, "RIFF", 4);
	put32(header + 4, (uint32_t)(36 + data_len));
	memcpy(header + 8, "WAVE", 4);
	memcpy(header + 12, "fmt ", 4);
	put32(header + 16, 16);
	put16(header + 20, float32 ? 3u : 1u);
	put16(header + 22, (uint16_t)channels);
	put32(header + 24, rate);
	put32(header + 28, rate * frame_bytes);
	put16(header + 32, (uint16_t)frame_bytes);
	put16(header + 34, (uint16_t)bits);
	memcpy(header + 36, "data", 4);
	put32(header + 40, (uint32_t)data_len);

	data = (unsigned char *)calloc(data_len ? data_len : 1, 1);
	if (!data)
		return false;
	for (i = 0; i < frames; i++) {
		for (c = 0; c < channels; c++) {
			unsigned char *p = data + i * frame_bytes + c * (bits / 8u);
			if (float32) {
				union {
					float f;
					uint32_t u;
				} value;
				value.f = (float)samples[i];
				put32(p, value.u);
			} else {
				double v = samples[i];
				if (v > 1.0)
					v = 1.0;
				if (v < -1.0)
					v = -1.0;
				put16(p, (uint16_t)(int16_t)lrint(v * 32767.0));
			}
		}
	}

	file = fopen(path, "wb");
	if (!file) {
		free(data);
		return false;
	}
	ok = fwrite(header, 1, sizeof(header), file) == sizeof(header) &&
	     fwrite(data, 1, data_len, file) == data_len;
	ok = (fclose(file) == 0) && ok;
	free(data);
	return ok;
}

/* Mean square of one window, for choosing where to look. */
static double window_energy(const double *x, size_t start, size_t len)
{
	double sum = 0;
	size_t i;

	for (i = 0; i < len; i++)
		sum += x[start + i] * x[start + i];
	return len ? sum / (double)len : 0.0;
}

/*
 * Picks up to WINDOWS_MAX window starts: one from every equal slice of the
 * recording, and inside a slice the loudest place. Every part of the file gets
 * a vote, so a loud chorus cannot decide the answer alone.
 * Returns the number of windows.
 */
static unsigned pick_windows(const double *x, size_t frames, size_t window_len,
			     size_t *starts)
{
	unsigned segments;
	size_t slice;
	unsigned chosen = 0;
	unsigned w;

	if (frames < window_len) {
		starts[0] = 0;
		return 1;
	}

	segments = (unsigned)(frames / window_len);
	if (segments > WINDOWS_MAX)
		segments = WINDOWS_MAX;
	if (segments == 0)
		segments = 1;
	slice = frames / (size_t)segments;

	for (w = 0; w < segments; w++) {
		size_t begin = (size_t)w * slice;
		size_t end = (w + 1u == segments) ? frames : begin + slice;
		size_t best_start = begin;
		double best_energy = 0.0;
		bool found = false;
		size_t pos;

		for (pos = begin; pos + window_len <= end; pos += window_len) {
			double energy = window_energy(x, pos, window_len);

			if (!found || energy > best_energy) {
				best_energy = energy;
				best_start = pos;
				found = true;
			}
		}
		/* A slice shorter than a window, or one that is silent all
		 * through, has nothing to add. */
		if (!found || best_energy <= 0.0)
			continue;
		starts[chosen++] = best_start;
	}

	if (chosen == 0) {
		starts[0] = 0;
		return 1;
	}
	return chosen;
}

/* Normalised correlation of one window at one lag. */
static double window_score(const double *s, size_t window_len, size_t lag)
{
	double num = 0.0;
	double e0 = 0.0;
	double e1 = 0.0;
	double den;
	size_t len = window_len - lag;
	size_t n;

	for (n = 0; n < len; n++) {
		double a = s[n];
		double b = s[n + lag];
		num += a * b;
		e0 += a * a;
		e1 += b * b;
	}
	den = sqrt(e0 * e1);
	return (den > 0.0) ? num / den : 0.0;
}

/*
 * One recording prepared for scanning: the first difference, the window length
 * and the windows the scan votes with. --compare asks the recording without
 * monitoring for a delay the other one reported, so the prepared form has to
 * outlive the choice of lag.
 */
struct prepared {
	double *pre;
	size_t window_len;
	unsigned windows;
	size_t starts[WINDOWS_MAX];
	size_t min_lag;
	size_t max_lag;
	size_t step;
};

static void prepared_free(struct prepared *p)
{
	free(p->pre);
	memset(p, 0, sizeof(*p));
}

/* exact: one lag, the one the other recording reported - no range clamps and
 * no "last lag left out", which are rules about a range. */
static bool prepared_init(struct prepared *p, const double *x, size_t frames,
			  unsigned rate, double min_lag_ms, double max_lag_ms,
			  bool exact)
{
	size_t i;

	memset(p, 0, sizeof(*p));
	p->window_len = (size_t)((double)rate * WINDOW_SECONDS);
	if (p->window_len > frames)
		p->window_len = frames;
	if (p->window_len < 2)
		return false;

	if (exact) {
		p->min_lag =
			(size_t)llround(min_lag_ms * (double)rate / 1000.0);
		p->max_lag = p->min_lag;
		p->step = 1;
		/* The overlap has to keep some signal at the lag. */
		if (p->min_lag < 1 || p->max_lag >= p->window_len / 2)
			return false;
	} else {
		p->min_lag = (size_t)floor(min_lag_ms * (double)rate / 1000.0);
		p->max_lag = (size_t)ceil(max_lag_ms * (double)rate / 1000.0);
		if (p->min_lag < 1)
			p->min_lag = 1;
		/* The overlap has to keep some signal at the longest lag. */
		if (p->max_lag >= p->window_len / 2)
			p->max_lag = p->window_len / 2;
		if (p->max_lag <= p->min_lag)
			return false;

		p->step = rate / 1000u;
		if (p->step < 1)
			p->step = 1;
		/* The last lag of the range is left out. Any note whose
		 * frequency divides 5 Hz repeats at 200 ms (20 periods of 100 Hz,
		 * 40 of 200 Hz), so a peak there says more about the range than
		 * about the recording. */
		if (p->max_lag > p->min_lag + p->step)
			p->max_lag -= p->step;
	}

	/* Correlate the first difference, not the signal. A delayed copy survives
	 * that filter unchanged (it is linear), while a steady bass note loses
	 * almost all of its energy and with it its false period. */
	p->pre = (double *)malloc(frames * sizeof(double));
	if (!p->pre)
		return false;
	p->pre[0] = x[0];
	for (i = 1; i < frames; i++)
		p->pre[i] = x[i] - x[i - 1];

	p->windows = pick_windows(p->pre, frames, p->window_len, p->starts);
	return true;
}

/* The correlation at one lag, over all windows together: a copy at one delay
 * adds up in every window, a note's own period differs from window to window
 * and cancels out. Also counts the windows that reach the threshold at that
 * lag on their own. */
static double prepared_score(const struct prepared *p, size_t lag,
			     double threshold, unsigned *agreeing)
{
	double num = 0.0;
	double e0 = 0.0;
	double e1 = 0.0;
	double den;
	double score;
	unsigned agree = 0;
	unsigned w;

	for (w = 0; w < p->windows; w++) {
		const double *s = p->pre + p->starts[w];
		size_t len = p->window_len - lag;
		size_t n;

		for (n = 0; n < len; n++) {
			double a = s[n];
			double b = s[n + lag];
			num += a * b;
			e0 += a * a;
			e1 += b * b;
		}
	}
	den = sqrt(e0 * e1);
	score = (den > 0.0) ? num / den : 0.0;

	/* A copy is in all windows; a period that only some passages share is
	 * not. */
	for (w = 0; w < p->windows; w++) {
		if (window_score(p->pre + p->starts[w], p->window_len, lag) >=
		    threshold)
			agree++;
	}

	if (agreeing)
		*agreeing = agree;
	return score;
}

/*
 * Scans every window on its own, keeps the strongest lag and counts how many
 * windows report the same delay. A loop feeds the mix twice at one delay, so it
 * shows up in most windows; music correlates at its own period, which differs
 * from window to window.
 */
static struct scan_result scan(const double *x, size_t frames, unsigned rate,
			       double min_lag_ms, double max_lag_ms,
			       double threshold)
{
	struct prepared p;
	struct scan_result result;
	size_t lag;

	memset(&result, 0, sizeof(result));
	if (!prepared_init(&p, x, frames, rate, min_lag_ms, max_lag_ms, false))
		return result;

	for (lag = p.min_lag; lag <= p.max_lag; lag += p.step) {
		double score = prepared_score(&p, lag, threshold, NULL);

		if (score > result.score) {
			result.score = score;
			result.lag_ms = (double)lag * 1000.0 / (double)rate;
			result.lag = lag;
		}
	}

	result.windows = p.windows;
	result.analysed_s =
		(double)p.windows * (double)p.window_len / (double)rate;
	if (result.lag > 0)
		result.score = prepared_score(&p, result.lag, threshold,
					      &result.agreeing);
	prepared_free(&p);
	return result;
}

/* The score one recording has at one delay, with its own windows and its own
 * sample rate. --compare asks the recording without monitoring for the delay it
 * found in the other one. */
static bool score_lag(const struct wav *w, double lag_ms, double threshold,
		      double *score, unsigned *agreeing)
{
	struct prepared p;

	if (!prepared_init(&p, w->samples, w->frames, w->rate, lag_ms, lag_ms,
			   true))
		return false;
	*score = prepared_score(&p, p.min_lag, threshold, agreeing);
	prepared_free(&p);
	return true;
}

/* Defined below, together with the verdict it belongs to. */
static bool reports_copy(const struct scan_result *r, double threshold);

static void print_scan(const char *path, const struct scan_result *r)
{
	printf("  %s: best %.1f ms, correlation %.2f, %u of %u window(s)\n",
	       path, r->lag_ms, r->score, r->agreeing, r->windows);
}

/*
 * Two recordings of the same material, one with monitoring and one without.
 * A normal loop only adds a copy at -6 dB, which is inside the range music
 * reaches on its own, so the two are compared instead of each against a fixed
 * bar: the delay the with-monitoring recording shows has to be missing from the
 * other one. A copy both recordings share is not the monitoring path.
 */
static int compare_recordings(const char *with_path, const char *without_path,
			      double threshold, double min_lag_ms,
			      double max_lag_ms)
{
	struct wav a;
	struct wav b;
	struct scan_result ra;
	struct scan_result rb;
	double score_b = 0.0;
	unsigned agree_b = 0;
	int status;

	printf("echo-scan: comparing '%s' (with monitoring) against '%s' "
	       "(without), threshold %.2f\n",
	       with_path, without_path, threshold);
	if (!wav_load(with_path, &a))
		return 2;
	if (!wav_load(without_path, &b)) {
		wav_free(&a);
		return 2;
	}

	ra = scan(a.samples, a.frames, a.rate, min_lag_ms, max_lag_ms,
		  threshold);
	rb = scan(b.samples, b.frames, b.rate, min_lag_ms, max_lag_ms,
		  threshold);
	if (ra.windows == 0 || ra.lag_ms <= 0.0 || rb.windows == 0) {
		printf("error: nothing to analyse\n");
		wav_free(&a);
		wav_free(&b);
		return 2;
	}
	print_scan(with_path, &ra);
	print_scan(without_path, &rb);

	if (!reports_copy(&ra, threshold)) {
		printf("PASS: no late copy in '%s' - nothing for the comparison to "
		       "explain\n",
		       with_path);
		wav_free(&a);
		wav_free(&b);
		return 0;
	}

	if (!score_lag(&b, ra.lag_ms, threshold, &score_b, &agree_b)) {
		printf("error: '%s' is too short to measure at %.1f ms\n",
		       without_path, ra.lag_ms);
		wav_free(&a);
		wav_free(&b);
		return 2;
	}
	printf("  at %.1f ms: '%s' %.2f, '%s' %.2f (%u of %u window(s))\n",
	       ra.lag_ms, with_path, ra.score, without_path, score_b, agree_b,
	       rb.windows);

	if (score_b < threshold) {
		printf("FAIL: '%s' repeats at %.1f ms and '%s' does not - the "
		       "monitoring path closes a loop\n",
		       with_path, ra.lag_ms, without_path);
		status = 1;
	} else {
		printf("PASS: both recordings repeat at %.1f ms - the copy is not "
		       "the monitoring path\n",
		       ra.lag_ms);
		status = 0;
	}

	wav_free(&a);
	wav_free(&b);
	return status;
}

/*
 * The verdict: a copy has to be strong enough and has to sit at the same lag
 * in most windows - a majority plus one, and at least one window. Scattered
 * lags are the material repeating itself, not a delayed copy.
 */
static bool reports_copy(const struct scan_result *r, double threshold)
{
	unsigned required;

	if (r->windows == 0 || r->score < threshold)
		return false;
	required = (r->windows + 2u) / 2u;
	return r->agreeing >= required;
}

/* --- self-test ----------------------------------------------------------- */

static uint32_t rng_state = 12345u;

static double noise(void)
{
	rng_state = rng_state * 1664525u + 1013904223u;
	return ((double)(rng_state >> 8) / 8388608.0) - 1.0;
}

static void fill_noise(double *buffer, size_t frames)
{
	size_t i;

	for (i = 0; i < frames; i++)
		buffer[i] = noise();
}

/* A note with a few harmonics: periodic, the way a bass line or a chord is. */
static double tone(double hz, size_t n, unsigned rate)
{
	double t = (double)n / (double)rate;
	double value = 0.0;
	int h;

	for (h = 1; h <= 5; h++)
		value += sin(2.0 * PI * hz * (double)h * t) / (double)h;
	return 0.5 * value;
}

/* Adds the signal to itself, delayed by delay frames at the given gain. */
static void add_copy(double *buffer, size_t frames, size_t delay, double gain)
{
	size_t i;

	if (delay >= frames)
		return;
	for (i = frames; i-- > delay;)
		buffer[i] += gain * buffer[i - delay];
}

/*
 * A monitoring loop: the signal is played, captured and summed back after the
 * loop delay, and that happens again on every trip. In place, so the gain
 * compounds - 0.9 is a loop that nearly runs away, 0.5 one that decays into
 * reverb.
 */
static void add_loop(double *buffer, size_t frames, size_t delay, double gain)
{
	size_t i;

	if (delay >= frames)
		return;
	for (i = delay; i < frames; i++)
		buffer[i] += gain * buffer[i - delay];
}

static int selftest_failures;

static void selftest_check(bool ok, const char *what)
{
	if (ok) {
		printf("ok: %s\n", what);
	} else {
		printf("FAIL: %s\n", what);
		selftest_failures++;
	}
}

static void selftest_scan(const char *path, double threshold, bool *detected,
			  double *lag_ms)
{
	struct wav w;
	struct scan_result r;

	*detected = false;
	*lag_ms = 0.0;
	if (!wav_load(path, &w)) {
		selftest_check(false, path);
		return;
	}
	r = scan(w.samples, w.frames, w.rate, LAG_MIN_MS, LAG_MAX_MS, threshold);
	*detected = reports_copy(&r, threshold);
	*lag_ms = r.lag_ms;
	printf("  %s: best %.2f at %.1f ms (threshold %.2f, %u of %u window(s))\n",
	       path, r.score, r.lag_ms, threshold, r.agreeing, r.windows);
	wav_free(&w);
}

static int selftest(void)
{
	const unsigned rate = 48000u;
	const size_t frames = rate / 2; /* 0.5 s: exactly one window */
	const size_t echo = (size_t)(rate * 40u / 1000u); /* 40 ms */
	double *signal = (double *)malloc(frames * sizeof(double));
	double *copy = (double *)malloc(frames * sizeof(double));
	double *silence;
	bool detected;
	double lag_ms;
	size_t n;

	if (!signal || !copy) {
		printf("FAIL: out of memory\n");
		free(signal);
		free(copy);
		return 1;
	}

	/* 1. Noise without a copy: nothing to find. */
	fill_noise(signal, frames);
	selftest_check(wav_write("echo-scan-1.wav", signal, frames, rate, 1, false),
		       "write a clean 16-bit recording");
	selftest_scan("echo-scan-1.wav", DEFAULT_THRESHOLD, &detected, &lag_ms);
	selftest_check(!detected, "a clean recording has no late copy");

	/* 2. A copy at the same level at 40 ms: the detector finds it. Scaled by
	 * half so the sum of two identical signals does not clip the WAV. */
	memcpy(copy, signal, frames * sizeof(double));
	add_copy(copy, frames, echo, 1.0);
	for (n = 0; n < frames; n++)
		copy[n] *= 0.5;
	selftest_check(wav_write("echo-scan-2.wav", copy, frames, rate, 1, false),
		       "write a 16-bit recording with a copy at 40 ms");
	selftest_scan("echo-scan-2.wav", DEFAULT_THRESHOLD, &detected, &lag_ms);
	selftest_check(detected, "the copy at 40 ms is found");
	selftest_check(detected && fabs(lag_ms - 40.0) <= 2.0,
		       "the reported lag is 40 ms");
	selftest_check(wav_write("echo-scan-3.wav", copy, frames, rate, 1, true),
		       "write the same signal as 32-bit float");
	selftest_scan("echo-scan-3.wav", DEFAULT_THRESHOLD, &detected, &lag_ms);
	selftest_check(detected && fabs(lag_ms - 40.0) <= 2.0,
		       "a float32 recording gives the same lag");

	/* 3. Quieter copies: -6 dB sits inside the range music reaches on its own,
	 * so it is below the default and needs a lowered threshold. -12 dB is
	 * quieter still. Both are what --threshold is for. */
	memcpy(copy, signal, frames * sizeof(double));
	add_copy(copy, frames, echo, 0.5);
	selftest_check(wav_write("echo-scan-4.wav", copy, frames, rate, 2, false),
		       "write a stereo recording with a -6 dB copy");
	selftest_scan("echo-scan-4.wav", DEFAULT_THRESHOLD, &detected, &lag_ms);
	selftest_check(!detected, "a -6 dB copy is below the default threshold");
	selftest_scan("echo-scan-4.wav", 0.35, &detected, &lag_ms);
	selftest_check(detected && fabs(lag_ms - 40.0) <= 2.0,
		       "a -6 dB copy is found with --threshold 0.35");

	memcpy(copy, signal, frames * sizeof(double));
	add_copy(copy, frames, echo, 0.25);
	selftest_check(wav_write("echo-scan-5b.wav", copy, frames, rate, 2, false),
		       "write a stereo recording with a -12 dB copy");
	selftest_scan("echo-scan-5b.wav", 0.15, &detected, &lag_ms);
	selftest_check(detected && fabs(lag_ms - 40.0) <= 2.0,
		       "a -12 dB copy is found with --threshold 0.15");

	/* 4. Silence must not divide by zero or report a copy. */
	silence = (double *)calloc(frames, sizeof(double));
	if (!silence) {
		printf("FAIL: out of memory\n");
		free(signal);
		free(copy);
		return 1;
	}
	selftest_check(wav_write("echo-scan-5.wav", silence, frames, rate, 1, false),
		       "write a silent recording");
	selftest_scan("echo-scan-5.wav", DEFAULT_THRESHOLD, &detected, &lag_ms);
	selftest_check(!detected, "silence has no late copy");
	free(silence);

	/* 5. A second copy found later than the first is the one that counts. */
	memcpy(copy, signal, frames * sizeof(double));
	add_copy(copy, frames, (size_t)(rate * 90u / 1000u), 1.0);
	for (n = 0; n < frames; n++)
		copy[n] *= 0.5;
	selftest_check(wav_write("echo-scan-6.wav", copy, frames, rate, 1, false),
		       "write a recording with a copy at 90 ms");
	selftest_scan("echo-scan-6.wav", DEFAULT_THRESHOLD, &detected, &lag_ms);
	selftest_check(detected && fabs(lag_ms - 90.0) <= 2.0,
		       "a copy at 90 ms is reported as 90 ms");

	/* 6. The shape the plugin's monitoring loop produces: not one copy but a
	 * decaying chain. A loop at 0.5 gain is the -6 dB case and stays below the
	 * default; a loop that nearly runs away has to be reported on its own. */
	memcpy(copy, signal, frames * sizeof(double));
	add_loop(copy, frames, echo, 0.5);
	selftest_check(wav_write("echo-scan-7.wav", copy, frames, rate, 1, false),
		       "write a monitoring loop with 0.5 loop gain");
	selftest_scan("echo-scan-7.wav", DEFAULT_THRESHOLD, &detected, &lag_ms);
	selftest_check(!detected,
		       "a decaying loop is below the default threshold");
	selftest_scan("echo-scan-7.wav", 0.35, &detected, &lag_ms);
	selftest_check(detected && fabs(lag_ms - 40.0) <= 2.0,
		       "a decaying loop is reported at 40 ms with --threshold 0.35");

	memcpy(copy, signal, frames * sizeof(double));
	add_loop(copy, frames, echo, 0.9);
	selftest_check(wav_write("echo-scan-8.wav", copy, frames, rate, 2, false),
		       "write a monitoring loop with 0.9 loop gain");
	selftest_scan("echo-scan-8.wav", DEFAULT_THRESHOLD, &detected, &lag_ms);
	selftest_check(detected && fabs(lag_ms - 40.0) <= 2.0,
		       "a loop that nearly runs away is reported at 40 ms");

	/* 7. Music: notes change twice per window, in a different key in every
	 * bar, with a drum hit on each change. Nothing repeats at one delay, so
	 * it is no echo - the case the threshold is calibrated against. */
	{
		const double notes[8] = {196.0, 246.9, 293.7, 329.6,
					 392.0, 440.0, 493.9, 587.3};
		size_t block = rate / 2;
		size_t notes_per_window = 2;
		double *music = (double *)malloc(block * 4u * sizeof(double));
		size_t b;

		if (!music) {
			printf("FAIL: out of memory\n");
			free(signal);
			free(copy);
			return 1;
		}
		for (b = 0; b < 4; b++) {
			size_t part = block / notes_per_window;

			for (n = 0; n < block; n++) {
				size_t index = (b * notes_per_window) + (n / part);
				double hz = notes[index % 8u];
				double since = (double)(n % part) / (double)rate;

				music[b * block + n] =
					0.6 * tone(hz, n, rate) +
					exp(-since * 30.0) * 0.5 * noise();
			}
		}
		selftest_check(wav_write("echo-scan-9.wav", music, block * 4u, rate,
					  1, false),
			       "write four bars of music");
		selftest_scan("echo-scan-9.wav", DEFAULT_THRESHOLD, &detected,
			      &lag_ms);
		selftest_check(!detected,
			       "music with changing notes is not an echo");
		free(music);
	}

	/* 8. Loud drums: a kick on every beat puts a 55 Hz tone in every window,
	 * and a tone has a period inside the lag range. Without the high-pass
	 * this scored 0.74 at 18 ms and was reported as a copy - the reason the
	 * scan correlates the first difference. */
	{
		size_t block = rate / 2;
		double *beat = (double *)malloc(block * 4u * sizeof(double));
		size_t b;

		if (!beat) {
			printf("FAIL: out of memory\n");
			free(signal);
			free(copy);
			return 1;
		}
		for (b = 0; b < 4; b++) {
			for (n = 0; n < block; n++) {
				double t = (double)n / (double)rate;
				double hit = fmod(t, 0.25);

				beat[b * block + n] =
					0.9 * sin(2.0 * PI * 55.0 * t) *
						exp(-18.0 * fmod(t, 0.5)) +
					0.4 * noise() * exp(-120.0 * hit);
			}
		}
		selftest_check(wav_write("echo-scan-10.wav", beat, block * 4u,
					  rate, 1, false),
			       "write four beats of loud drums");
		selftest_scan("echo-scan-10.wav", DEFAULT_THRESHOLD, &detected,
			      &lag_ms);
		selftest_check(!detected,
			       "a kick with a period is not a late copy");
		free(beat);
	}

	/* 9. --compare: the copy is in the recording with monitoring and not in
	 * the clean one, so the monitoring path is to blame - and when both
	 * recordings have it, it is not. */
	selftest_check(compare_recordings("echo-scan-2.wav", "echo-scan-1.wav",
					  DEFAULT_THRESHOLD, LAG_MIN_MS,
					  LAG_MAX_MS) == 1,
		       "--compare blames the monitoring path for a copy only one "
		       "recording has");
	selftest_check(compare_recordings("echo-scan-2.wav", "echo-scan-2.wav",
					  DEFAULT_THRESHOLD, LAG_MIN_MS,
					  LAG_MAX_MS) == 0,
		       "--compare blames no path when both recordings have the copy");

	free(signal);
	free(copy);

	remove("echo-scan-1.wav");
	remove("echo-scan-2.wav");
	remove("echo-scan-3.wav");
	remove("echo-scan-4.wav");
	remove("echo-scan-5.wav");
	remove("echo-scan-5b.wav");
	remove("echo-scan-6.wav");
	remove("echo-scan-7.wav");
	remove("echo-scan-8.wav");
	remove("echo-scan-9.wav");
	remove("echo-scan-10.wav");

	if (selftest_failures) {
		printf("%d check(s) failed\n", selftest_failures);
		return 1;
	}
	printf("all self-test checks passed\n");
	return 0;
}

/* --- command line -------------------------------------------------------- */

static void usage(void)
{
	printf("usage: echo-scan [--threshold <0..1>] [--min-lag-ms <n>] "
	       "[--max-lag-ms <n>] <file.wav>\n"
	       "       echo-scan [--threshold <0..1>] --compare "
	       "<with-monitoring.wav> <without.wav>\n"
	       "       echo-scan --selftest\n");
}

int main(int argc, char **argv)
{
	double threshold = DEFAULT_THRESHOLD;
	double min_lag_ms = LAG_MIN_MS;
	double max_lag_ms = LAG_MAX_MS;
	const char *path = NULL;
	const char *files[2] = {NULL, NULL};
	int file_count = 0;
	bool compare = false;
	struct wav w;
	struct scan_result r;
	bool detected;
	int i;

	if (argc >= 2 && strcmp(argv[1], "--selftest") == 0)
		return selftest();

	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--threshold") == 0 && i + 1 < argc) {
			threshold = atof(argv[++i]);
		} else if (strcmp(argv[i], "--min-lag-ms") == 0 && i + 1 < argc) {
			min_lag_ms = atof(argv[++i]);
		} else if (strcmp(argv[i], "--max-lag-ms") == 0 && i + 1 < argc) {
			max_lag_ms = atof(argv[++i]);
		} else if (strcmp(argv[i], "--compare") == 0) {
			compare = true;
		} else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
			usage();
			return 0;
		} else if (argv[i][0] == '-') {
			printf("error: unknown option '%s'\n", argv[i]);
			usage();
			return 2;
		} else if (file_count < 2) {
			files[file_count++] = argv[i];
		} else {
			printf("error: more than two input files\n");
			return 2;
		}
	}

	if (compare && file_count != 2) {
		printf("error: --compare needs two files: the recording with "
		       "monitoring, then the one without\n");
		usage();
		return 2;
	}
	if (!compare && file_count != 1) {
		usage();
		return 2;
	}
	if (threshold <= 0.0 || threshold > 1.0) {
		printf("error: --threshold has to be above 0 and at most 1\n");
		return 2;
	}
	if (compare)
		return compare_recordings(files[0], files[1], threshold,
					  min_lag_ms, max_lag_ms);
	path = files[0];

	if (!wav_load(path, &w))
		return 2;
	if (w.frames < MIN_FRAMES) {
		printf("error: '%s' has %zu frames - too short to measure\n", path,
		       w.frames);
		wav_free(&w);
		return 2;
	}

	printf("echo-scan: %s, %u ch, %u Hz, %.2f s\n", path, w.channels, w.rate,
	       (double)w.frames / (double)w.rate);

	r = scan(w.samples, w.frames, w.rate, min_lag_ms, max_lag_ms, threshold);
	if (r.windows == 0 || r.lag_ms <= 0.0) {
		printf("error: nothing to analyse in '%s'\n", path);
		wav_free(&w);
		return 2;
	}

	printf("  analysed %.2f s in %u window(s)\n", r.analysed_s, r.windows);
	detected = reports_copy(&r, threshold);
	printf("  best late copy: %.1f ms, correlation %.2f (threshold %.2f)\n",
	       r.lag_ms, r.score, threshold);
	if (detected)
		printf("  %u of %u windows report that delay - one fixed delay\n",
		       r.agreeing, r.windows);
	else if (r.score >= threshold)
		printf("  %u of %u windows report that delay - the rest repeat at "
		       "other lags\n", r.agreeing, r.windows);
	else
		printf("  %u of %u windows report that delay\n", r.agreeing,
		       r.windows);

	wav_free(&w);

	if (detected) {
		printf("FAIL: a fixed late copy at %.1f ms - the sound reaches the "
		       "mix twice\n", r.lag_ms);
		return 1;
	}
	if (r.score >= threshold) {
		printf("PASS: the strongest correlation is at a lag that does not "
		       "repeat - music, not a loop\n");
		return 0;
	}
	printf("PASS: no late copy in this recording\n");
	return 0;
}
