#!/usr/bin/env bash
#
# The Linux checks of this project, run inside the image built from Dockerfile.
#
#   master-mix-checks.sh [plugin|tests|pulse|all]
#
#   plugin  configure + build the real plugin target against Ubuntu's
#           libobs-dev, with -Werror and -Wl,--no-undefined - the same flags
#           .github/workflows/linux-plugin-build.yml uses. This is the only
#           target that compiles src/master-mix-output-pulse.c.
#   tests   configure with MASTER_MIX_TESTS_WERROR=ON, build and run the five
#           suites through ctest. These need no OBS SDK and no Qt.
#   pulse   run .github/scripts/pulse-headless-test.sh against the module built
#           by "plugin": private PulseAudio daemon + null sink, OBS under Xvfb,
#           assert that the plugin's sink input appears and is uncorked.
#   all     plugin, tests, pulse (default)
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

# Prints which OBS the plugin is compiled against - the image is rolling, so
# this is the one line that says what a green run actually means.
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
	cmake -S "$src" -B "$build_root/plugin" -G Ninja \
		-DCMAKE_BUILD_TYPE=Release \
		-DMASTER_MIX_BUILD_TESTS=OFF \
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

run_pulse_test() {
	local module=$build_root/plugin/master-audio-mix.so
	if [ ! -f "$module" ]; then
		echo "error: $module not found - run the plugin step first (docker/run.sh plugin)" >&2
		exit 2
	fi

	echo "== headless PulseAudio test (OBS $(command -v obs))"
	# The script sets up its own HOME/XDG dirs and unsets PULSE_SERVER, so it
	# cannot pick up anything from the container environment.
	bash "$src/.github/scripts/pulse-headless-test.sh" \
		"$module" "$src/data/locale"

	# Second scenario, same daemon: a device that cannot be opened has to fail
	# visibly (log + dock status line) instead of handing back an output that
	# silently plays nothing.
	echo "== headless PulseAudio test: a device that cannot be opened"
	MM_TEST_DEVICE=mm_no_such_sink MM_TEST_EXPECT_FAILURE=1 \
		bash "$src/.github/scripts/pulse-headless-test.sh" \
		"$module" "$src/data/locale"
}

require cmake
require ctest

case "$step" in
plugin | build)
	build_plugin
	;;
tests | ctest)
	run_unit_tests
	;;
pulse)
	run_pulse_test
	;;
all)
	build_plugin
	run_unit_tests
	run_pulse_test
	;;
*)
	echo "usage: $0 [plugin|tests|pulse|all]" >&2
	exit 2
	;;
esac

echo "== PASS: $step"
