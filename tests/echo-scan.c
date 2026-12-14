/*
 * echo-scan - find a late copy of the audio in a recording.
 *
 * The monitor path can put the master bus into the mix a second time (monitoring
 * to the device that OBS records as Desktop Audio closes a loop). The result is
 * audible as reverb, but "there is a reverb" is not a measurement. This tool
 * measures it: it takes a recording, correlates the signal with itself over a
 * lag range of 2-200 ms, and reports the strongest late copy.
 *
 * A clean recording scores near 0 at every non-zero lag. A second copy at 40 ms
 * and the same level scores near 1, at half the level (about -6 dB) near 0.5.
 * The threshold is 0.30 by default, which is roughly a copy at -10 dB - well
 * above what a listener would call reverb.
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
 *   echo-scan --selftest
 *
 * Exit status: 0 no late copy, 1 late copy found, 2 bad input - so a script can
 * use it as a test. The self-test needs no audio file: it generates its own
 * signals, writes them as WAV and scans them, so the detector is covered in CI
 * where no OBS and no recording exist.
 *
 * This is test tooling: it is built with the unit tests, never shipped, and it
 * depends on nothing but the C standard library.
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

/* What a recording can contain. More channels are possible in WAV; the scan
 * only needs one, so the rest are skipped. */
#define WAV_MAX_CHANNELS 8u

/* One window is half a second: long enough for a 200 ms lag to leave signal in
 * the overlap, short enough that two windows cost a fraction of a second. */
#define WINDOW_SECONDS 0.5

/* Two windows, taken where the recording is loudest. Silence in between would
 * only dilute the correlation. */
#define WINDOWS_MAX 2u

#define LAG_MIN_MS 2.0
#define LAG_MAX_MS 200.0

/* Roughly a copy at -10 dB. Below that the reverb is a taste question, not a
 * defect; pass --threshold to look lower. */
#define DEFAULT_THRESHOLD 0.30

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
	unsigned windows;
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
 * Picks up to WINDOWS_MAX window starts at the loudest, non-overlapping places.
 * Returns the number of windows.
 */
static unsigned pick_windows(const double *x, size_t frames, size_t window_len,
			     size_t *starts)
{
	size_t blocks = frames / window_len;
	size_t chosen = 0;
	unsigned w;

	if (blocks == 0) {
		starts[0] = 0;
		return 1;
	}

	for (w = 0; w < WINDOWS_MAX; w++) {
		size_t best_block = 0;
		double best_energy = -1.0;
		size_t b;

		for (b = 0; b < blocks; b++) {
			double energy;
			size_t used;
			bool skip = false;

			for (used = 0; used < chosen; used++) {
				/* Half a window apart is still the same loud
				 * part of the recording; two windows there add
				 * nothing. */
				size_t a = starts[used] / window_len;
				size_t d = (b > a) ? b - a : a - b;
				if (d < 2)
					skip = true;
			}
			if (skip)
				continue;

			energy = window_energy(x, b * window_len, window_len);
			if (energy > best_energy) {
				best_energy = energy;
				best_block = b;
			}
		}
		if (best_energy <= 0.0)
			break;
		starts[chosen++] = best_block * window_len;
	}

	if (chosen == 0) {
		starts[0] = 0;
		return 1;
	}
	return (unsigned)chosen;
}

/*
 * Normalised cross-correlation of the signal with itself over the lag range.
 * The score at a lag is the pooled correlation over all windows, so a copy that
 * sits in one loud window is not diluted by silence.
 */
static struct scan_result scan(const double *x, size_t frames, unsigned rate,
			       double min_lag_ms, double max_lag_ms)
{
	size_t window_len = (size_t)((double)rate * WINDOW_SECONDS);
	size_t starts[WINDOWS_MAX];
	unsigned windows;
	size_t min_lag;
	size_t max_lag;
	size_t lag;
	struct scan_result result;

	memset(&result, 0, sizeof(result));
	if (window_len > frames)
		window_len = frames;
	if (window_len < 2)
		return result;

	min_lag = (size_t)floor(min_lag_ms * (double)rate / 1000.0);
	max_lag = (size_t)ceil(max_lag_ms * (double)rate / 1000.0);
	if (min_lag < 1)
		min_lag = 1;
	/* The overlap has to keep some signal at the longest lag. */
	if (max_lag >= window_len / 2)
		max_lag = window_len / 2;
	if (max_lag <= min_lag)
		return result;

	windows = pick_windows(x, frames, window_len, starts);

	for (lag = min_lag; lag <= max_lag; lag++) {
		double num = 0.0;
		double e0 = 0.0;
		double e1 = 0.0;
		double den;
		double score;
		unsigned w;

		for (w = 0; w < windows; w++) {
			const double *s = x + starts[w];
			size_t len = window_len - lag;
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
		if (score > result.score) {
			result.score = score;
			result.lag_ms = (double)lag * 1000.0 / (double)rate;
		}
	}

	result.windows = windows;
	result.analysed_s = (double)windows * (double)window_len / (double)rate;
	return result;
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
	r = scan(w.samples, w.frames, w.rate, LAG_MIN_MS, LAG_MAX_MS);
	*detected = r.score >= threshold;
	*lag_ms = r.lag_ms;
	printf("  %s: best %.2f at %.1f ms (threshold %.2f, %u window(s))\n", path,
	       r.score, r.lag_ms, threshold, r.windows);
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

	/* 2. The same noise with a copy at 40 ms: the detector finds it. */
	memcpy(copy, signal, frames * sizeof(double));
	add_copy(copy, frames, echo, 0.5);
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

	/* 3. A quiet copy (-12 dB) is below the default threshold and above a
	 * lowered one - that is what --threshold is for. */
	memcpy(copy, signal, frames * sizeof(double));
	add_copy(copy, frames, echo, 0.25);
	selftest_check(wav_write("echo-scan-4.wav", copy, frames, rate, 2, false),
		       "write a stereo recording with a quiet copy");
	selftest_scan("echo-scan-4.wav", DEFAULT_THRESHOLD, &detected, &lag_ms);
	selftest_check(!detected, "a -12 dB copy is below the default threshold");
	selftest_scan("echo-scan-4.wav", 0.15, &detected, &lag_ms);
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
	add_copy(copy, frames, (size_t)(rate * 90u / 1000u), 0.6);
	selftest_check(wav_write("echo-scan-6.wav", copy, frames, rate, 1, false),
		       "write a recording with a copy at 90 ms");
	selftest_scan("echo-scan-6.wav", DEFAULT_THRESHOLD, &detected, &lag_ms);
	selftest_check(detected && fabs(lag_ms - 90.0) <= 2.0,
		       "a copy at 90 ms is reported as 90 ms");

	/* 6. The shape the plugin's monitoring loop produces: not one copy but a
	 * decaying chain. Both a reverb-like loop and one that nearly runs away
	 * have to be reported at the loop delay. */
	memcpy(copy, signal, frames * sizeof(double));
	add_loop(copy, frames, echo, 0.5);
	selftest_check(wav_write("echo-scan-7.wav", copy, frames, rate, 1, false),
		       "write a monitoring loop with 0.5 loop gain");
	selftest_scan("echo-scan-7.wav", DEFAULT_THRESHOLD, &detected, &lag_ms);
	selftest_check(detected && fabs(lag_ms - 40.0) <= 2.0,
		       "a decaying loop is reported at 40 ms");

	memcpy(copy, signal, frames * sizeof(double));
	add_loop(copy, frames, echo, 0.9);
	selftest_check(wav_write("echo-scan-8.wav", copy, frames, rate, 2, false),
		       "write a monitoring loop with 0.9 loop gain");
	selftest_scan("echo-scan-8.wav", DEFAULT_THRESHOLD, &detected, &lag_ms);
	selftest_check(detected && fabs(lag_ms - 40.0) <= 2.0,
		       "a loop that nearly runs away is reported at 40 ms");

	free(signal);
	free(copy);

	remove("echo-scan-1.wav");
	remove("echo-scan-2.wav");
	remove("echo-scan-3.wav");
	remove("echo-scan-4.wav");
	remove("echo-scan-5.wav");
	remove("echo-scan-6.wav");
	remove("echo-scan-7.wav");
	remove("echo-scan-8.wav");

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
	       "       echo-scan --selftest\n");
}

int main(int argc, char **argv)
{
	double threshold = DEFAULT_THRESHOLD;
	double min_lag_ms = LAG_MIN_MS;
	double max_lag_ms = LAG_MAX_MS;
	const char *path = NULL;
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
		} else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
			usage();
			return 0;
		} else if (argv[i][0] == '-') {
			printf("error: unknown option '%s'\n", argv[i]);
			usage();
			return 2;
		} else if (!path) {
			path = argv[i];
		} else {
			printf("error: more than one input file\n");
			return 2;
		}
	}

	if (!path) {
		usage();
		return 2;
	}
	if (threshold <= 0.0 || threshold > 1.0) {
		printf("error: --threshold has to be above 0 and at most 1\n");
		return 2;
	}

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

	r = scan(w.samples, w.frames, w.rate, min_lag_ms, max_lag_ms);
	if (r.windows == 0 || r.lag_ms <= 0.0) {
		printf("error: nothing to analyse in '%s'\n", path);
		wav_free(&w);
		return 2;
	}

	printf("  analysed %.2f s in %u window(s)\n", r.analysed_s, r.windows);
	detected = r.score >= threshold;
	printf("  best late copy: %.1f ms, correlation %.2f (threshold %.2f)\n",
	       r.lag_ms, r.score, threshold);

	wav_free(&w);

	if (detected) {
		printf("FAIL: a late copy of the audio is in this recording - the "
		       "sound reaches it twice\n");
		return 1;
	}
	printf("PASS: no late copy in this recording\n");
	return 0;
}
