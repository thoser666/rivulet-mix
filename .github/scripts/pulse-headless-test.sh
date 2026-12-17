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
# Exits 0 only when the expectation below held and the OBS log is free of
# plugin load errors. Needs: obs (OBS 30+, tested against 30 and 33),
# pulseaudio (for the daemon and pactl), xvfb, and a GL driver that works
# without a GPU (mesa llvmpipe).
#
# Environment:
#
#   MM_TEST_DEVICE          device id the plugin should open (default: default)
#   MM_TEST_EXPECT_FAILURE  set to 1 for the negative case: the device is not
#                           in the server's sink list, so the plugin must keep
#                           it without opening anything, report it in the dock's
#                           status line and put no stream on the server. That
#                           is the regression test for a stored device that is
#                           gone - dropping it silently and opening it anyway
#                           (which can only fail) both fail here.
#
#   MM_TEST_LATE_DEVICE     a sink name to create *after* OBS has started. The
#                           sink must not exist at startup: the plugin keeps
#                           the selection and then has to notice the new sink
#                           and open it by itself, with no user action. This is
#                           the regression test for the device housekeeping
#                           running on the plugin's own timer instead of the
#                           dock's meter refresh.
#
#   MM_TEST_LOOP            set to 1 for the monitoring-loop case: the scene
#                           collection has a Desktop Audio source on the
#                           default sink, monitoring is on and the master gain
#                           is 0 (so the loop is detected without running
#                           away). The plugin has to log one monitoring-loop
#                           line that names the source and the device, and
#                           must not repeat it while the loop stays.
#
#   MM_TEST_LOST_DEVICE     a sink name that exists at startup and is unloaded
#                           while the master plays on it, then created again.
#                           The plugin has to notice the loss, say so in the
#                           dock's status line, keep the selection (no fallback
#                           to another sink) and reopen the device when it comes
#                           back - into that sink again, which the plugin's own
#                           "Started output in '<sink>'" line has to name; a
#                           stream that merely exists somewhere does not count.
#                           This is the regression test for the lost state the
#                           backends latch and for the core's retry holding the
#                           selection instead of dropping it.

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

# Scenario. "default" resolves to the null sink started below and must play;
# any other name is passed to the plugin as-is, which is how the negative case
# asks for a sink that does not exist.
device=${MM_TEST_DEVICE:-default}
expect_failure=${MM_TEST_EXPECT_FAILURE:-0}

# The late case is the opposite of the failure case: an unknown sink has to be
# kept first and then appear, so both together make no sense.
late_device=${MM_TEST_LATE_DEVICE:-}
if [ -n "${late_device}" ]; then
	if [ "${expect_failure}" = "1" ]; then
		echo "error: MM_TEST_LATE_DEVICE and MM_TEST_EXPECT_FAILURE exclude each other" >&2
		exit 2
	fi
	device=${late_device}
fi

# The loss case starts with the device present (it has to play first) and takes
# it away in the middle of the run, so it excludes the other two modes.
lost_device=${MM_TEST_LOST_DEVICE:-}
if [ -n "${lost_device}" ]; then
	if [ "${expect_failure}" = "1" ] || [ -n "${late_device}" ]; then
		echo "error: MM_TEST_LOST_DEVICE excludes MM_TEST_EXPECT_FAILURE and MM_TEST_LATE_DEVICE" >&2
		exit 2
	fi
	device=${lost_device}
fi

loop_test=${MM_TEST_LOOP:-0}
if [ "${loop_test}" = "1" ]; then
	if [ "${expect_failure}" = "1" ] || [ -n "${late_device}" ] || [ -n "${lost_device}" ]; then
		echo "error: MM_TEST_LOOP excludes the other MM_TEST_* modes" >&2
		exit 2
	fi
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
	# This runs as the EXIT trap and, on a cancelled job, as the INT/TERM trap
	# first - and the exit below would then fire the EXIT trap a second time.
	# Everything here (the kills, the log dump) is meant to happen once.
	trap - EXIT INT TERM
	if [ -n "${obs_pid}" ]; then
		# Signal the whole process group, not just the xvfb-run wrapper:
		# Xvfb and OBS are its children and survive a kill of the wrapper.
		# They then keep the display and the audio server busy, and the
		# next run (the failure scenario in the same container) hangs on
		# startup with a truncated log.
		kill -TERM -"${obs_pid}" 2>/dev/null ||
			kill -TERM "${obs_pid}" 2>/dev/null || true
		# Wait for the whole group to be empty, not only for the wrapper:
		# OBS writes its configuration while it shuts down, and a process
		# that was still there made the rm below fail with "Directory not
		# empty" - which, with set -e, turned a run whose assertions had all
		# passed into a red one. If anything ignores SIGTERM, escalate
		# instead of hanging here.
		for _ in $(seq 1 40); do
			kill -0 -"${obs_pid}" 2>/dev/null || break
			sleep 0.25
		done
		if kill -0 -"${obs_pid}" 2>/dev/null; then
			kill -KILL -"${obs_pid}" 2>/dev/null || true
		fi
		wait "${obs_pid}" 2>/dev/null || true
	fi
	if [ "${pulse_started}" = "1" ]; then
		pulseaudio --kill >/dev/null 2>&1 || true
	fi
	# A failing run has to leave evidence behind: in CI nobody can re-run it
	# with a work directory, and "the device was not detected" alone does not
	# say whether OBS never started, the plugin never loaded or the server
	# moved the stream somewhere unexpected. Dump before removing the work
	# directory, so the tails are also there when there is no work directory.
	if [ "${status}" -ne 0 ]; then
		echo "--- obs.log (tail) ---" >&2
		tail -n 60 "${work}/obs.log" 2>/dev/null >&2 || true
		echo "--- pulse.log (tail) ---" >&2
		tail -n 20 "${work}/pulse.log" 2>/dev/null >&2 || true
	fi
	if [ "${keep_work}" = "0" ]; then
		# The exit status belongs to the assertions, not to the teardown: a
		# work directory that cannot be removed must not decide whether the
		# run was green.
		rm -rf "${work}" || true
	fi
	exit "${status}"
}
trap cleanup EXIT INT TERM

# Waits for a line in the OBS log. $1 pattern, $2 attempts of 0.25 s each.
# Fails early when OBS exited - a log that stops growing will never match.
wait_for_log() {
	for _ in $(seq 1 "${2:-200}"); do
		if grep -q "$1" "${work}/obs.log" 2>/dev/null; then
			return 0
		fi
		kill -0 "${obs_pid}" 2>/dev/null || return 1
		sleep 0.25
	done
	return 1
}

# Waits until the log holds at least $2 lines matching $1; $3 attempts of
# 0.25 s. For a message the log already contains once: the first open of a
# device logs the same "Started output in '<sink>'" as its reopen, so "the line
# is there" would be true before anything happened.
wait_for_log_count() {
	for _ in $(seq 1 "${3:-200}"); do
		count=$(grep -c "$1" "${work}/obs.log" 2>/dev/null || true)
		if [ "${count:-0}" -ge "${2}" ]; then
			return 0
		fi
		kill -0 "${obs_pid}" 2>/dev/null || return 1
		sleep 0.25
	done
	return 1
}

# True while the plugin has a sink input on the server.
stream_present() {
	pactl list sink-inputs 2>/dev/null | grep -q 'Master Audio Mix'
}

# Waits for that sink input to appear; $1 attempts of 0.25 s, like wait_for_log.
wait_for_stream() {
	for _ in $(seq 1 "${1:-200}"); do
		if stream_present; then
			return 0
		fi
		kill -0 "${obs_pid}" 2>/dev/null || return 1
		sleep 0.25
	done
	return 1
}

# Waits until the server reports the stream as uncorked, i.e. the plugin has
# pushed a full target buffer of real audio blocks into it.
wait_for_uncorked() {
	for _ in $(seq 1 "${1:-40}"); do
		if pactl list sink-inputs 2>/dev/null | grep -q 'Corked: no'; then
			return 0
		fi
		sleep 0.25
	done
	return 1
}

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

# The loss case needs the module id of its own sink to unload it later. A
# server that loads module-rescue-streams would rescue the stream to the default
# sink; the backend treats that move as a loss as well (the device the user
# selected is gone either way), but the scenario is meant to test the plain
# case, not the rescue module, so it is unloaded when present. This image's
# default.pa does not load it, so the unload is a guard for other servers
# rather than a setup step.
lost_module=
if [ -n "${lost_device}" ]; then
	rescue=$(pactl list modules short |
		awk -F'\t' '$2 == "module-rescue-streams" { print $1 }')
	if [ -n "${rescue}" ]; then
		pactl unload-module "${rescue}" >/dev/null
	fi
	lost_module=$(pactl load-module module-null-sink \
		sink_name="${lost_device}" \
		sink_properties=device.description=MasterMixLost)
fi

echo "== installing the plugin into a throw-away OBS configuration"
config_root="${XDG_CONFIG_HOME}/obs-studio"
plugin_dir="${config_root}/plugins/master-audio-mix"
mkdir -p "${plugin_dir}/bin/64bit" "${plugin_dir}/data"
cp "${module}" "${plugin_dir}/bin/64bit/master-audio-mix.so"
cp -r "${locale_dir}" "${plugin_dir}/data/locale"

# Skip the first-run wizard so OBS reaches FINISHED_LOADING (which is where the
# plugin loads its per-profile settings and opens the output device).
#
# The profile and the scene collection are prepared instead of letting OBS
# create them: the plugin's settings file has to land in the profile OBS will
# actually load. A profile directory without basic.ini counts as unusable from
# OBS 33 on - OBS silently switched to a freshly created "Untitled2" and never
# read the settings, which looked exactly like a plugin that opens no device -
# so the file OBS itself writes for a profile is prepared here as well. The
# [Basic] selection is written to both ini files because it moved from
# global.ini to user.ini at some point; the values are the ones OBS uses by
# default, so an OBS that ignores them ends up in the same place.
basic_ini='[Basic]
Profile=Untitled
ProfileDir=Untitled
SceneCollection=Untitled
SceneCollectionFile=Untitled.json
'
printf '[General]\nFirstRun=false\n\n%s' "${basic_ini}" \
	> "${config_root}/global.ini"
printf '%s' "${basic_ini}" > "${config_root}/user.ini"

profile_dir="${config_root}/basic/profiles/Untitled"
mkdir -p "${profile_dir}" "${config_root}/basic/scenes"
if [ "${loop_test}" = "1" ]; then
	# Desktop Audio as a global output source on the default sink, OBS
	# monitoring on the default device (the plugin reads a missing
	# MonitoringDeviceId as "default" just as OBS does), and the master gain
	# at 0 so the detected loop stays silent instead of building up.
	printf '[General]\nName=Untitled\n\n[Audio]\nMonitoringDeviceId=default\n' \
		> "${profile_dir}/basic.ini"
	printf '%s\n' \
		'{"current_scene":"","scene_order":[],"sources":[],"DesktopAudioDevice1":{"id":"pulse_output_capture","versioned_id":"pulse_output_capture","name":"Desktop Audio","settings":{"device_id":"default"},"mixers":255,"sync":0,"flags":0,"volume":0.0,"balance":0.5,"enabled":true,"muted":false,"monitoring_type":0,"private_settings":{}}}' \
		> "${config_root}/basic/scenes/Untitled.json"
	printf '{"monitoring":true,"gain":0.0}\n' \
		> "${profile_dir}/master-audio-mix.json"
else
	printf '[General]\nName=Untitled\n' > "${profile_dir}/basic.ini"
	printf '{"current_scene":"","scene_order":[],"sources":[]}\n' \
		> "${config_root}/basic/scenes/Untitled.json"
	printf '{"output_device":"%s"}\n' "${device}" \
		> "${profile_dir}/master-audio-mix.json"
fi

# setsid puts xvfb-run, Xvfb and OBS into one process group of their own, so
# cleanup can take all three down together (see cleanup()).
echo "== starting OBS under Xvfb"
setsid xvfb-run -a -s "-screen 0 1280x720x24" \
	obs --disable-shutdown-check --disable-missing-files-check \
	>"${work}/obs.log" 2>&1 &
obs_pid=$!

fail=0
if [ "${expect_failure}" = "1" ]; then
	echo "== waiting for the missing device to be reported"
	reported=0
	for _ in $(seq 1 200); do
		if grep -q 'is not connected; keeping the selection' \
			"${work}/obs.log"; then
			reported=1
			break
		fi
		if ! kill -0 "${obs_pid}" 2>/dev/null; then
			echo "error: OBS exited before the device was reported" >&2
			break
		fi
		sleep 0.25
	done

	if [ "${reported}" != "1" ]; then
		echo "error: the missing device '${device}' was not kept and reported" >&2
		fail=1
	fi

	# It must not even be tried: opening a sink that is not in the list can
	# only fail, and the retry loop would then keep attempting it forever.
	if grep -q 'failed to create device output' "${work}/obs.log"; then
		echo "error: the missing device was opened instead of kept" >&2
		fail=1
	fi

	# The point of this case is the dock, not the log: the status line has
	# to carry the message (the dock logs the text it displays). It does that
	# from its refresh timer, one tick after the message was reported, so
	# this waits instead of racing it.
	# The pattern also requires the device id, so a message that lost its
	# %1 substitution or its text (the locale values have to be quoted, or
	# OBS stops reading them at the first space) fails here too.
	shown=0
	for _ in $(seq 1 40); do
		if grep -q "\\[Master Audio Mix\\] status: .*${device}" \
			"${work}/obs.log"; then
			shown=1
			break
		fi
		sleep 0.25
	done
	if [ "${shown}" != "1" ]; then
		echo "error: the dock never showed a status message" >&2
		fail=1
	fi

	# And nothing may have been opened on the server for that device.
	if pactl list sink-inputs 2>/dev/null | grep -q 'Master Audio Mix'; then
		echo "error: a stream appeared for a device that is not connected" >&2
		fail=1
	fi
elif [ -n "${late_device}" ]; then
	echo "== waiting for the plugin to keep the missing device '${late_device}'"
	if ! wait_for_log 'is not connected; keeping the selection' 200; then
		echo "error: the missing device '${device}' was not kept" >&2
		fail=1
	fi

	# It must not have been opened before it existed.
	if pactl list sink-inputs 2>/dev/null | grep -q 'Master Audio Mix'; then
		echo "error: a stream appeared for a device that is not connected" >&2
		fail=1
	fi

	echo "== creating the sink '${late_device}' while OBS runs"
	pactl load-module module-null-sink sink_name="${late_device}" \
		sink_properties=device.description=MasterMixLate >/dev/null

	# No user action here and no dock involvement: the plugin's own timer has
	# to notice the sink and open it.
	if ! wait_for_log "output device '${late_device}' is connected again" 200; then
		echo "error: the device that appeared later was never opened" >&2
		fail=1
	fi

	stream=0
	for _ in $(seq 1 200); do
		if pactl list sink-inputs 2>/dev/null | grep -q 'Master Audio Mix'; then
			stream=1
			break
		fi
		kill -0 "${obs_pid}" 2>/dev/null || break
		sleep 0.25
	done
	if [ "${stream}" != "1" ]; then
		echo "error: no 'Master Audio Mix' stream appeared for the late device" >&2
		fail=1
	else
		uncorked=0
		for _ in $(seq 1 40); do
			if pactl list sink-inputs | grep -q 'Corked: no'; then
				uncorked=1
				break
			fi
			sleep 0.25
		done
		if [ "${uncorked}" != "1" ]; then
			echo "error: the late device's stream stayed corked (no audio pushed)" >&2
			fail=1
		else
			echo "== the late device was opened and is playing"
		fi
	fi
elif [ "${loop_test}" = "1" ]; then
	echo "== waiting for the monitoring loop warning"
	if ! wait_for_log 'monitoring loop' 200; then
		echo "error: the plugin did not log the monitoring loop" >&2
		fail=1
	else
		line=$(grep 'monitoring loop' "${work}/obs.log" | head -n 1)
		echo "${line}"
		case "${line}" in
		*"Desktop Audio"*) ;;
		*) echo "error: the loop line does not name the source: ${line}" >&2; fail=1 ;;
			esac
		case "${line}" in
		*"MasterMixTest"*) ;;
		*) echo "error: the loop line does not name the device: ${line}" >&2; fail=1 ;;
			esac
		case "${line}" in
		*"via monitoring"*) ;;
		*) echo "error: the loop line does not name the monitoring path: ${line}" >&2; fail=1 ;;
			esac

		# The warning is written once per appearance, not once per
		# timer tick: the loop is still present a few seconds later and
		# the log must still hold exactly one line.
		sleep 3
		count=$(grep -c 'monitoring loop' "${work}/obs.log" || true)
		if [ "${count:-0}" != "1" ]; then
			echo "error: the monitoring loop was logged ${count:-0} times, expected 1" >&2
			fail=1
		else
			echo "== the loop was logged once and named source, device and path"
		fi
	fi
elif [ -n "${lost_device}" ]; then
	echo "== waiting for the stream on '${lost_device}'"
	if ! wait_for_stream 200; then
		echo "error: no 'Master Audio Mix' stream appeared on '${lost_device}'" >&2
		fail=1
	elif ! wait_for_uncorked 40; then
		echo "error: the stream on '${lost_device}' stayed corked (no audio pushed)" >&2
		fail=1
	else
		echo "== unloading the sink '${lost_device}' while the master plays on it"
		pactl unload-module "${lost_module}" >/dev/null

		# Three things have to happen, in this order: the backend notices
		# that the stream is no longer on its sink (PulseAudio moves it to
		# another sink instead of terminating it, so nothing else fails),
		# the dock's status line names the device, and the selection is kept
		# - the retry finds the id missing from the sink list and waits for
		# it instead of opening a different device.
		if ! wait_for_log "output device '${lost_device}' stopped working" 200; then
			echo "error: the vanished device was not detected as lost" >&2
			fail=1
		fi

		shown=0
		for _ in $(seq 1 40); do
			if grep -q "\\[Master Audio Mix\\] status: .*${lost_device}" \
				"${work}/obs.log"; then
				shown=1
				break
			fi
			sleep 0.25
		done
		if [ "${shown}" != "1" ]; then
			echo "error: the dock never showed a status message for the lost device" >&2
			fail=1
		fi

		if ! wait_for_log 'is gone while being retried; waiting for it' 200; then
			echo "error: the lost device was not kept as a waiting selection" >&2
			fail=1
		fi

		# While the device is gone nothing may play: the plugin must not
		# fall back to another sink, and the profile still has to name the
		# device it is waiting for. The lost output is discarded by the core
		# once the retry saw the id missing, so its stream can take a moment
		# to leave the server - wait for that instead of sampling once.
		gone=0
		for _ in $(seq 1 40); do
			if ! stream_present; then
				gone=1
				break
			fi
			sleep 0.25
		done
		if [ "${gone}" != "1" ]; then
			echo "error: the plugin opened another device while its own was gone" >&2
			fail=1
		fi
		if ! grep -q "\"output_device\":\"${lost_device}\"" \
			"${profile_dir}/master-audio-mix.json"; then
			echo "error: the lost device was dropped from the profile" >&2
			fail=1
		fi

		# How often the plugin said it opened the device so far. The first open
		# logged the same line, so the reopen below has to be one line more -
		# "the line is there" would already be true at this point.
		opened_before=$(grep -c "Started output in '${lost_device}'" \
			"${work}/obs.log" 2>/dev/null || true)
		if [ "${opened_before:-0}" -lt 1 ]; then
			echo "error: the plugin never logged 'Started output in' for the first stream" >&2
			fail=1
		fi

		echo "== creating the sink '${lost_device}' again"
		lost_module=$(pactl load-module module-null-sink \
			sink_name="${lost_device}" \
			sink_properties=device.description=MasterMixLost)

		# No user action: the pending selection has to be noticed by the
		# plugin's own timer, opened, and fed with audio again.
		if ! wait_for_log "output device '${lost_device}' is connected again" 400; then
			echo "error: the device that came back was never reopened" >&2
			fail=1
		elif ! wait_for_log_count "Started output in '${lost_device}'" \
			$((opened_before + 1)) 200; then
			echo "error: the stopped output was not reopened in '${lost_device}'" >&2
			echo "(the log has no new 'Started output in' line for it)" >&2
			fail=1
		elif ! wait_for_stream 200; then
			echo "error: no 'Master Audio Mix' stream appeared after the device came back" >&2
			fail=1
		elif ! wait_for_uncorked 40; then
			echo "error: the reopened stream stayed corked (no audio pushed)" >&2
			fail=1
		else
			echo "== the device came back and the master plays on it again"
		fi
	fi
else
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

	if [ "${found}" != "1" ]; then
		echo "error: no 'Master Audio Mix' sink input appeared" >&2
		echo "--- sink inputs ---" >&2
		pactl list sink-inputs >&2 2>/dev/null || true
		fail=1
	else
		echo "== sink input found:"
		pactl list sink-inputs | sed -n '/Master Audio Mix/,$p' | head -n 25

		# The stream starts corked and is uncorked once a full target
		# buffer is queued - which only happens when audio blocks
		# really arrive.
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

if [ "${expect_failure}" = "1" ]; then
	echo "== PASS: the missing device '${device}' was kept and reported"
elif [ "${loop_test}" = "1" ]; then
	echo "== PASS: the monitoring loop was detected and logged once"
elif [ -n "${late_device}" ]; then
	echo "== PASS: the device '${late_device}' appeared later and was opened by itself"
elif [ -n "${lost_device}" ]; then
	echo "== PASS: the device '${lost_device}' was lost, kept and reopened"
else
	echo "== PASS: the PulseAudio backend opened a device and pushed audio"
fi
