#!/usr/bin/env bash
#
# Headless runtime test for the PulseAudio device output.
#
# The Linux plugin build job only proves that src/master-mix-output-pulse.c
# compiles and links; nothing in CI ever opened a PulseAudio stream. This
# script does: it starts a private PulseAudio daemon with a null sink, installs
# the freshly built plugin into a throw-away OBS configuration, starts OBS
# under Xvfb with that configuration, and checks that the plugin
#  1. is loaded by OBS at all (the module failed to load otherwise),
#  2. created its "Master Audio Mix" playback stream on the null sink,
#  3. uncorked it, i.e. actually pushed audio into the sink.
#
# The device is selected through the profile settings file rather than the UI:
# master-audio-mix.json with {"output_device":"default"} makes
# master_mix_load_settings() open the system default sink on startup, which is
# exactly the path a user takes with the Output Device combo box.
#
# Usage: pulse-headless-test.sh <plugin.so> <locale-dir> [workdir]
#
#   <plugin.so>   the built master-audio-mix.so (or .dll on Windows)
#   <locale-dir>  the plugin's data/locale directory
#   [workdir]     keep all files (logs, config, capture) in this directory
#                 instead of a temporary one that is removed on exit
#
# Exits 0 only when the stream was found, uncorked and the OBS log is free of
# plugin load errors. Needs: obs (OBS 30+), pulseaudio, pulseaudio-utils,
# xvfb, and a GL driver that works without a GPU (mesa llvmpipe).

set -euo pipefail

module=${1:?usage: pulse-headless-test.sh <plugin.so> <locale-dir> [workdir]}
locale_dir=${2:?usage: pulse-headless-test.sh <plugin.so> <locale-dir> [workdir]}
if [ ! -f "${module}" ]; then
	echo "error: plugin module '${module}' not found" >&2
	exit 2
fi
if [ ! -d "${locale_dir}" ]; then
	echo "error: locale directory '${locale_dir}' not found" >&2
	exit 2
fi

keep_work=0
if [ -n "${3:-}" ]; then
	work=$3
	keep_work=1
else
	work=$(mktemp -d)
fi
mkdir -p "${work}"

obs_pid=
pulse_started=0

cleanup() {
	status=$?
	if [ -n "${obs_pid}" ] && kill -0 "${obs_pid}" 2>/dev/null; then
		kill "${obs_pid}" 2>/dev/null || true
		wait "${obs_pid}" 2>/dev/null || true
	fi
	if [ "${pulse_started}" = "1" ]; then
		pulseaudio --kill >/dev/null 2>&1 || true
	fi
	if [ "${keep_work}" = "0" ]; then
		rm -rf "${work}"
	elif [ "${status}" -ne 0 ]; then
		echo "--- obs.log (tail) ---" >&2
		tail -n 60 "${work}/obs.log" 2>/dev/null >&2 || true
		echo "--- pulse.log (tail) ---" >&2
		tail -n 20 "${work}/pulse.log" 2>/dev/null >&2 || true
	fi
	exit "${status}"
}
trap cleanup EXIT INT TERM

# Private session: no system PulseAudio socket, no host OBS configuration.
# PULSE_SERVER has to go as well - distributions that ship a session server
# (WSLg, a desktop session) point it at *their* socket, and the test would then
# measure that server instead of the private daemon started below.
unset PULSE_SERVER
export XDG_RUNTIME_DIR="${work}/runtime"
export XDG_CONFIG_HOME="${work}/config"
export HOME="${work}/home"
mkdir -p "${XDG_RUNTIME_DIR}" "${XDG_CONFIG_HOME}" "${HOME}"
chmod 700 "${XDG_RUNTIME_DIR}"

echo "== starting PulseAudio with a null sink"
pulseaudio --daemonize=yes --exit-idle-time=-1 --disallow-exit \
	--log-target="file:${work}/pulse.log"
pulse_started=1
for _ in $(seq 1 50); do
	pactl info >/dev/null 2>&1 && break
	sleep 0.2
done
pactl info >/dev/null
pactl load-module module-null-sink sink_name=mm_test_null \
	sink_properties=device.description=MasterMixTest >/dev/null
pactl set-default-sink mm_test_null

echo "== installing the plugin into a throw-away OBS configuration"
config_root="${XDG_CONFIG_HOME}/obs-studio"
plugin_dir="${config_root}/plugins/master-audio-mix"
mkdir -p "${plugin_dir}/bin/64bit" "${plugin_dir}/data"
cp "${module}" "${plugin_dir}/bin/64bit/master-audio-mix.so"
cp -r "${locale_dir}" "${plugin_dir}/data/locale"

# Skip the first-run wizard so OBS reaches FINISHED_LOADING (which is where the
# plugin loads its per-profile settings and opens the output device).
printf '[General]\nFirstRun=false\n' > "${config_root}/global.ini"

profile_dir="${config_root}/basic/profiles/Untitled"
mkdir -p "${profile_dir}"
printf '{"output_device":"default"}\n' > "${profile_dir}/master-audio-mix.json"

echo "== starting OBS under Xvfb"
xvfb-run -a -s "-screen 0 1280x720x24" \
	obs --disable-shutdown-check --disable-missing-files-check \
	>"${work}/obs.log" 2>&1 &
obs_pid=$!

echo "== waiting for the Master Audio Mix playback stream"
found=0
for _ in $(seq 1 200); do
	if pactl list sink-inputs 2>/dev/null | grep -q 'Master Audio Mix'; then
		found=1
		break
	fi
	if ! kill -0 "${obs_pid}" 2>/dev/null; then
		echo "error: OBS exited before the output stream appeared" >&2
		break
	fi
	sleep 0.25
done

fail=0
if [ "${found}" != "1" ]; then
	echo "error: no 'Master Audio Mix' sink input appeared" >&2
	echo "--- sink inputs ---" >&2
	pactl list sink-inputs >&2 2>/dev/null || true
	fail=1
else
	echo "== sink input found:"
	pactl list sink-inputs | sed -n '/Master Audio Mix/,$p' | head -n 25

	# The stream starts corked and is uncorked once a full target buffer is
	# queued - which only happens when audio blocks really arrive.
	uncorked=0
	for _ in $(seq 1 40); do
		if pactl list sink-inputs | grep -q 'Corked: no'; then
			uncorked=1
			break
		fi
		sleep 0.25
	done
	if [ "${uncorked}" != "1" ]; then
		echo "error: the output stream stayed corked (no audio pushed)" >&2
		fail=1
	else
		echo "== output stream is uncorked (audio is flowing)"
	fi
fi

# The plugin logs "Started output in '<sink>'" only after the stream connected,
# and OBS logs every module it could not load.
if ! grep -q '\[Master Audio Mix\]' "${work}/obs.log"; then
	echo "error: the plugin never logged anything - it did not load" >&2
	fail=1
fi
if grep -qE 'Failed to load module|undefined symbol' "${work}/obs.log"; then
	echo "error: OBS could not load the plugin:" >&2
	grep -E 'Failed to load module|undefined symbol' "${work}/obs.log" >&2
	fail=1
fi

echo "== plugin log lines:"
grep -E '\[Master Audio Mix\]' "${work}/obs.log" || true

if [ "${fail}" -ne 0 ]; then
	exit 1
fi

echo "== PASS: the PulseAudio backend opened a device and pushed audio"
