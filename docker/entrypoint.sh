#!/usr/bin/env bash
#
# The Linux checks of this project, run inside the image built from Dockerfile.
#
#   master-mix-checks.sh [locale|docs|plugin|tests|tsan|asan|pulse|all]
#
#   locale  perl .github/scripts/check-locale.pl: every MasterAudioMix.* key
#           the code uses exists in every file under data/locale, no locale
#           defines a key the code never uses, every value with whitespace is
#           quoted, and a value names the same %1-%4 placeholders as en-US
#           does for that key. No SDK and no build needed.
#   docs    perl .github/scripts/check-docs.pl: the OBS versions in README.md,
#           INSTALL.md and the release-notes template may not claim an OBS
#           older than the 30 the module runs on, and each of them has to name
#           the 33 a release is built for. No SDK and no build needed.
#   plugin  configure + build the real plugin target against Arch's obs-studio,
#           with -Werror and -Wl,--no-undefined - the same flags
#           .github/workflows/linux-plugin-build.yml uses. This is the only
#           target that compiles src/master-mix-output-pulse.c.
#   tests   configure with MASTER_MIX_TESTS_WERROR=ON, build and run the seven
#           suites through ctest (including the echo-scan self-test). These need
#           no OBS SDK and no Qt.
#   tsan    the same suites under ThreadSanitizer (races).
#   asan    the same suites under AddressSanitizer + UndefinedBehaviorSanitizer
#           (memory errors and undefined behaviour).
#   pulse   run .github/scripts/pulse-headless-test.sh against the module built
#           by "plugin" four times: private PulseAudio daemon + null sink, OBS
#           under Xvfb, assert that the plugin's sink input appears and is
#           uncorked; then the same for a device that is missing at startup, for
#           one that only appears while OBS runs, and for one that is unloaded
#           while the master plays on it and comes back.
#   all     locale, docs, plugin, tests, tsan, asan, pulse (default)
#
# The source is expected at /src (bind mount) and the build output goes to
# /src/build/docker, which is git-ignored - a checkout stays clean and a plain
# host build in build/ is not disturbed.
#
# Everything here is a copy of the CI steps on purpose: the point of the image
# is to reproduce locally what CI does, so a difference between the two is a
# bug in this file, not a feature.
set -euo pipefail

src=${SRC_DIR:-/src}
build_root=${BUILD_DIR:-${src}/build/docker}
step=${1:-all}

# Where the OBS and Qt CMake config packages live. FindObsSdk.cmake resolves
# libobs/obs-frontend-api through CMAKE_PREFIX_PATH in config mode, and the
# directory differs per distribution: Arch installs them straight into
# /usr/lib/cmake, Debian/Ubuntu into the multiarch directory, 64-bit RPM
# distributions into /usr/lib64. The first one that actually contains libobs
# wins, so the image can change distribution without touching this script.
cmake_prefix=
for candidate in /usr/lib/cmake /usr/lib64/cmake \
		/usr/lib/$(uname -m)-linux-gnu/cmake; do
	if [ -d "$candidate/libobs" ]; then
		cmake_prefix=$candidate
		break
	fi
done
if [ -z "$cmake_prefix" ]; then
	echo "error: no libobs CMake package found - rebuild the image (docker/run.sh with REBUILD=1)" >&2
	exit 2
fi

# Prints which OBS the plugin is compiled against. Both halves of the pin in
# docker/Dockerfile (the image digest and the Arch Linux Archive snapshot) fix
# it, so this line reads the same in every rebuild; a changed version means a
# pin moved. It is still the one line that says what a green run means.
obs_version=$(sed -n 's/^set(PACKAGE_VERSION "\(.*\)")/\1/p' \
	"$cmake_prefix/libobs/libobsConfigVersion.cmake" 2>/dev/null | head -n 1)
echo "== OBS SDK ${obs_version:-unknown} (CMake packages in $cmake_prefix)"

require() {
	if ! command -v "$1" >/dev/null 2>&1; then
		echo "error: '$1' is missing - rebuild the image (docker/run.sh with REBUILD=1)" >&2
		exit 2
	fi
}

build_plugin() {
	echo "== configuring the plugin against OBS $obs_version (Release, -Werror, --no-undefined)"

	# A release build names its version (release.yml passes the tag's);
	# without it CMake uses the development version from CMakeLists.txt. It
	# reaches the plugin's log line and data/manifest.json, which the release
	# packages take from this build tree.
	local version_args=()
	if [ -n "${MASTER_MIX_VERSION:-}" ]; then
		version_args=("-DMASTER_MIX_VERSION=$MASTER_MIX_VERSION")
	fi

	cmake -S "$src" -B "$build_root/plugin" -G Ninja \
		-DCMAKE_BUILD_TYPE=Release \
		-DMASTER_MIX_BUILD_TESTS=OFF \
		${version_args[@]+"${version_args[@]}"} \
		-DCMAKE_PREFIX_PATH="$cmake_prefix" \
		-DCMAKE_C_FLAGS=-Werror \
		-DCMAKE_CXX_FLAGS=-Werror \
		-DCMAKE_MODULE_LINKER_FLAGS=-Wl,--no-undefined

	echo "== building master-audio-mix"
	cmake --build "$build_root/plugin" --target master-audio-mix

	# The PulseAudio backend is the only source compiled exclusively on Linux.
	# Make sure the platform switch really picked it instead of silently
	# falling back to the null backend.
	test -f "$build_root/plugin/CMakeFiles/master-audio-mix.dir/src/master-mix-output-pulse.c.o"
	test -f "$build_root/plugin/master-audio-mix.so"
	ls -l "$build_root/plugin/master-audio-mix.so"
}

run_unit_tests() {
	echo "== configuring the unit tests (-Werror, no OBS SDK)"
	cmake -S "$src" -B "$build_root/tests" -G Ninja \
		-DCMAKE_BUILD_TYPE=RelWithDebInfo \
		-DMASTER_MIX_BUILD_TESTS=ON \
		-DMASTER_MIX_TESTS_WERROR=ON

	echo "== building the unit tests"
	cmake --build "$build_root/tests"

	echo "== ctest"
	ctest --test-dir "$build_root/tests" --output-on-failure
}

# The two sanitizer legs of .github/workflows/linux-tests.yml. They need no
# OBS SDK either - the tested units are OBS-free - but they need libasan,
# libtsan and libubsan from the toolchain, which the image's gcc provides.
#
# The environment is the one CI sets, so a report that fails there fails here
# too: without halt_on_error a sanitizer only warns and the run stays green.
run_sanitizer_tests() {
	local sanitizers=$1 name=$2 dir=$build_root/sanitize-$2

	echo "== configuring the unit tests under $name ($sanitizers, -Werror)"
	cmake -S "$src" -B "$dir" -G Ninja \
		-DCMAKE_BUILD_TYPE=RelWithDebInfo \
		-DMASTER_MIX_BUILD_TESTS=ON \
		-DMASTER_MIX_TESTS_WERROR=ON \
		-DMASTER_MIX_TESTS_SANITIZE="$sanitizers"

	echo "== building the unit tests ($name)"
	cmake --build "$dir"

	echo "== ctest ($name)"
	TSAN_OPTIONS=${TSAN_OPTIONS:-halt_on_error=1} \
		ASAN_OPTIONS=${ASAN_OPTIONS:-halt_on_error=1:detect_leaks=1} \
		UBSAN_OPTIONS=${UBSAN_OPTIONS:-halt_on_error=1:print_stacktrace=1} \
		ctest --test-dir "$dir" --output-on-failure
}

run_pulse_test() {
	local module=$build_root/plugin/master-audio-mix.so
	if [ ! -f "$module" ]; then
		echo "error: $module not found - run the plugin step first (docker/run.sh plugin)" >&2
		exit 2
	fi

	echo "== headless PulseAudio test (OBS $(command -v obs))"

	# One directory per run, kept after the run: the script only dumps the
	# log tails to stderr, and a failed CI run uploads these instead. The
	# path is inside the build tree, so it lands on the bind-mounted
	# checkout and not inside the container.
	local pulse_work=$build_root/pulse
	mkdir -p "$pulse_work"
	# The script sets up its own HOME/XDG dirs and unsets PULSE_SERVER, so it
	# cannot pick up anything from the container environment.
	bash "$src/.github/scripts/pulse-headless-test.sh" \
		"$module" "$src/data/locale" "$pulse_work/main"

	# Second scenario, own private daemon like every run: a device that is not in
	# the sink list has to be kept and reported (log + dock status line) without
	# being opened - not dropped, and not opened into an output that silently
	# plays nothing.
	echo "== headless PulseAudio test: a device that is not connected"
	MM_TEST_DEVICE=mm_no_such_sink MM_TEST_EXPECT_FAILURE=1 \
		bash "$src/.github/scripts/pulse-headless-test.sh" \
		"$module" "$src/data/locale" "$pulse_work/missing"

	# Third scenario: a sink that appears while OBS is already running. The
	# device housekeeping runs on the plugin's own timer, so it has to notice
	# the new sink and open it without anyone touching the dock or the device
	# list - which is exactly what a dock-bound retry could not do.
	echo "== headless PulseAudio test: a device that appears while OBS runs"
	MM_TEST_LATE_DEVICE=mm_late_sink \
		bash "$src/.github/scripts/pulse-headless-test.sh" \
		"$module" "$src/data/locale" "$pulse_work/late"

	# Fourth scenario: the sink is unloaded while the master plays on it. The
	# backend has to latch the loss, the core has to keep the selection and wait,
	# and the sink is then created again - the plugin has to reopen it and push
	# audio into it, with no dock and no user action.
	echo "== headless PulseAudio test: a device that disappears while OBS runs"
	MM_TEST_LOST_DEVICE=mm_lost_sink \
		bash "$src/.github/scripts/pulse-headless-test.sh" \
		"$module" "$src/data/locale" "$pulse_work/lost"

	# Fifth scenario: the monitoring loop check, which runs in the core on the
	# plugin's own timer. Desktop Audio captures the default sink, monitoring
	# plays on it and the master gain is 0, so the loop is detected without
	# building up; the warning has to be logged once and name source, device
	# and path.
	echo "== headless PulseAudio test: a monitoring loop"
	MM_TEST_LOOP=1 \
		bash "$src/.github/scripts/pulse-headless-test.sh" \
		"$module" "$src/data/locale" "$pulse_work/loop"
}

run_locale_check() {
	require perl
	echo "== checking the locale keys against the code"
	perl "$src/.github/scripts/check-locale.pl" "$src/src" "$src/data/locale"
}

run_doc_check() {
	require perl
	echo "== checking the documented OBS versions"
	perl "$src/.github/scripts/check-docs.pl"
}

require cmake
require ctest

case "$step" in
locale | locales)
	run_locale_check
	;;
docs | doc)
	run_doc_check
	;;
plugin | build)
	build_plugin
	;;
tests | ctest)
	run_unit_tests
	;;
tsan)
	run_sanitizer_tests thread tsan
	;;
asan)
	run_sanitizer_tests address,undefined asan
	;;
pulse)
	run_pulse_test
	;;
all)
	run_locale_check
	run_doc_check
	build_plugin
	run_unit_tests
	run_sanitizer_tests thread tsan
	run_sanitizer_tests address,undefined asan
	run_pulse_test
	;;
*)
	echo "usage: $0 [locale|plugin|tests|tsan|asan|pulse|all]" >&2
	exit 2
	;;
esac

echo "== PASS: $step"
