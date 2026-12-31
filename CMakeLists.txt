cmake_minimum_required(VERSION 3.22)

# ---------------------------------------------------------------------------
# Version
#
# The only version written down in this repository. A release overrides it
# from the tag (release.yml passes -DMASTER_MIX_VERSION=<tag version>) and
# everything else follows: MASTER_MIX_VERSION in the plugin (it logs it on
# load), project() below, data/manifest.json - generated from
# data/manifest.json.in with it - and, through the release scripts, the file
# names. Bump the default together with the release; it is only what a plain
# development build gets.
# ---------------------------------------------------------------------------
# An explicit -D wins and is cached in the build tree, so later configures of
# that same tree keep it - release.yml passes the version from the tag that way.
# Without a -D the development version below is used; that one is a plain
# variable, so bumping it takes effect on the next configure.
if(NOT DEFINED MASTER_MIX_VERSION)
  set(MASTER_MIX_VERSION "1.1.1")
endif()

# project() only takes a numeric version, so a pre-release tag's suffix
# ("1.1.0-rc1") is cut off for it. Everything a user sees keeps the full
# string: the plugin's load log line, data/manifest.json and the file names.
if(NOT MASTER_MIX_VERSION MATCHES "^[0-9]+(\\.[0-9]+)+")
  message(FATAL_ERROR
    "MASTER_MIX_VERSION '${MASTER_MIX_VERSION}' has to start with a numeric version")
endif()
string(REGEX MATCH "^[0-9]+(\\.[0-9]+)+" MASTER_MIX_PROJECT_VERSION
  "${MASTER_MIX_VERSION}")

project(master-audio-mix VERSION ${MASTER_MIX_PROJECT_VERSION} LANGUAGES C CXX)

# The manifest names the version to OBS, so it is generated here instead of
# being a second file to keep in sync. The install rules at the bottom ship
# this copy, and the release packages are built from that installed tree -
# the checkout only carries the template.
configure_file(data/manifest.json.in
  "${CMAKE_CURRENT_BINARY_DIR}/data/manifest.json" @ONLY)

# ---------------------------------------------------------------------------
# Options
# ---------------------------------------------------------------------------
option(ENABLE_FRONTEND_API "Use obs-frontend-api for UI functionality" ON)
option(ENABLE_QT "Use Qt functionality" ON)
option(MASTER_MIX_BUILD_TESTS "Build the standalone unit tests" ON)
option(MASTER_MIX_TESTS_WERROR "Build the unit tests with -Werror (GCC/Clang)" OFF)
set(MASTER_MIX_TESTS_SANITIZE "" CACHE STRING
  "Sanitizers for the unit tests (GCC/Clang), e.g. thread or address,undefined")
set_property(CACHE MASTER_MIX_TESTS_SANITIZE PROPERTY STRINGS "" thread address "address,undefined")

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

# ---------------------------------------------------------------------------
# Unit tests
#
# The tested units deliberately have no OBS dependency, so these targets build
# and run on any machine with a C compiler - no OBS SDK, no Qt. On Linux that
# is the fast feedback loop:
#
#   cmake -S . -B build -DMASTER_MIX_TESTS_WERROR=ON
#   cmake --build build
#   ctest --test-dir build --output-on-failure
#
# Add -DMASTER_MIX_TESTS_SANITIZE=thread (races) or
# -DMASTER_MIX_TESTS_SANITIZE=address,undefined (memory/UB) for a sanitizer run;
# both need GCC or Clang, neither needs the OBS SDK.
# ---------------------------------------------------------------------------
if(MASTER_MIX_BUILD_TESTS)
  enable_testing()
  find_package(Threads REQUIRED)

  function(master_mix_add_test name)
    add_executable(${name} ${ARGN})
    target_include_directories(${name} PRIVATE src)
    set_target_properties(${name} PROPERTIES
      C_STANDARD 11
      C_STANDARD_REQUIRED ON
    )
    target_link_libraries(${name} PRIVATE Threads::Threads)

    if(MSVC)
      # /WX mirrors the -Werror the GCC builds use: a level-4 warning in test
      # code fails the MSVC job instead of scrolling past in the log.
      target_compile_options(${name} PRIVATE /W4 /WX)
    else()
      target_compile_options(${name} PRIVATE -Wall -Wextra)
      if(MASTER_MIX_TESTS_WERROR)
        target_compile_options(${name} PRIVATE -Werror)
      endif()
      # fabsf() and friends; not needed on Windows.
      target_link_libraries(${name} PRIVATE m)
    endif()

    if(MASTER_MIX_TESTS_SANITIZE)
      if(MSVC)
        message(FATAL_ERROR
          "MASTER_MIX_TESTS_SANITIZE needs GCC or Clang; MSVC has no "
          "libasan/libtsan for these test targets.")
      endif()
      target_compile_options(${name} PRIVATE
        -fsanitize=${MASTER_MIX_TESTS_SANITIZE} -fno-omit-frame-pointer)
      target_link_options(${name} PRIVATE
        -fsanitize=${MASTER_MIX_TESTS_SANITIZE})
    endif()

    add_test(NAME ${name} COMMAND ${name})
  endfunction()

  master_mix_add_test(master-mix-dsp-tests
    src/master-mix-dsp.c
    tests/test_master_mix_dsp.c
  )

  master_mix_add_test(master-mix-dsp-edge-tests
    src/master-mix-dsp.c
    tests/test_master_mix_dsp_edge.c
  )

  # Timestamp arithmetic for feeding the bus into OBS (header-only, no OBS
  # dependency). Guards the invariants that keep OBS from growing its audio
  # buffering - see src/master-mix-ts.h.
  master_mix_add_test(master-mix-ts-tests
    tests/test_master_mix_ts.c
  )

  # Audio cycle tracking: when is a set of per-track blocks one complete
  # cycle, and when does a mix count as silent?
  master_mix_add_test(master-mix-cycle-tests
    src/master-mix-cycle.c
    tests/test_master_mix_cycle.c
  )

  # "Trim All Sources" bookkeeping: base volumes and the persisted journal.
  master_mix_add_test(master-mix-trim-tests
    src/master-mix-trim.c
    tests/test_master_mix_trim.c
  )

  # Output device selection: a persisted device that is not connected keeps its
  # selection and is opened once it is back.
  master_mix_add_test(master-mix-device-tests
    src/master-mix-device.c
    tests/test_master_mix_device.c
  )

  # Loudness / RMS / true-peak meter (K-weighting, momentary and short-term
  # LUFS, streaming warning flags).
  master_mix_add_test(master-mix-loudness-tests
    src/master-mix-loudness.c
    tests/test_master_mix_loudness.c
  )

  # Master-bus compressor (feed-forward, stereo linked).
  master_mix_add_test(master-mix-compress-tests
    src/master-mix-compress.c
    tests/test_master_mix_compress.c
  )

  # Auto-ducking envelope (trigger track lowers target track).
  master_mix_add_test(master-mix-duck-tests
    src/master-mix-duck.c
    tests/test_master_mix_duck.c
  )

  # Encoder (stream) mix guard: track selection masks, OBS routing parser
  # and the unclamped sum of the selected track mixes.
  master_mix_add_test(master-mix-stream-tests
    src/master-mix-stream.c
    tests/test_master_mix_stream.c
  )

  # Parametric master-bus EQ (five fixed bands, stereo-linked biquads).
  master_mix_add_test(master-mix-eq-tests
    src/master-mix-eq.c
    tests/test_master_mix_eq.c
  )

  # Mixer presets: state defaults, sanitizing, store operations.
  master_mix_add_test(master-mix-preset-tests
    src/master-mix-preset.c
    src/master-mix-eq.c
    tests/test_master_mix_preset.c
  )

  # Per-track faders and mute (plugin bus stage).
  master_mix_add_test(master-mix-track-tests
    src/master-mix-track.c
    src/master-mix-dsp.c
    tests/test_master_mix_track.c
  )

  # Bus recorder ring buffer (single-producer/single-consumer, audio thread
  # side of the recorder).
  master_mix_add_test(master-mix-ring-tests
    src/master-mix-ring.c
    tests/test_master_mix_ring.c
  )

  # Bus recorder WAV writer (header, sizes, float/PCM16/PCM24, refresh,
  # failure handling) with real temporary files.
  master_mix_add_test(master-mix-wav-tests
    src/master-mix-wav.c
    tests/test_master_mix_wav.c
  )

  # Bus recorder writer thread: several push blocks, ring wraparound,
  # exclusive file creation and a write error in the writer thread.
  master_mix_add_test(master-mix-recorder-tests
    src/master-mix-ring.c
    src/master-mix-wav.c
    src/master-mix-recorder.c
    tests/test_master_mix_recorder.c
  )

  # Integration tests for the OBS-facing glue in master-mix.c (preset cursor,
  # trim recall, send lifecycle/retry, loop detection, settings round trip).
  # The real master-mix.c runs against the small OBS API stubs in
  # tests/obs-stubs, so the target still needs no OBS SDK or Qt.
  master_mix_add_test(master-mix-integration-tests
    src/master-mix.c
    src/master-mix-dsp.c
    src/master-mix-cycle.c
    src/master-mix-trim.c
    src/master-mix-device.c
    src/master-mix-loudness.c
    src/master-mix-compress.c
    src/master-mix-duck.c
    src/master-mix-eq.c
    src/master-mix-preset.c
    src/master-mix-stream.c
    src/master-mix-track.c
    src/master-mix-ring.c
    src/master-mix-wav.c
    src/master-mix-recorder.c
    tests/test_master_mix_integration.c
    tests/obs-stubs/obs-stub.c
  )
  target_include_directories(master-mix-integration-tests BEFORE
    PRIVATE tests/obs-stubs
  )

  # Not a suite of the plugin: a tool that measures a recording. It reports a
  # late copy of the audio (the monitor path feeding the mix twice) at its lag
  # and strength, so reverb is a number instead of an impression. Its self-test
  # generates its own signals and WAV files, so it needs no recording and no
  # OBS - a real one is scanned by hand: echo-scan recording.wav.
  add_executable(echo-scan tests/echo-scan.c)
  set_target_properties(echo-scan PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED ON
  )
  if(MSVC)
    target_compile_options(echo-scan PRIVATE /W4 /WX)
  else()
    target_compile_options(echo-scan PRIVATE -Wall -Wextra)
    if(MASTER_MIX_TESTS_WERROR)
      target_compile_options(echo-scan PRIVATE -Werror)
    endif()
    target_link_libraries(echo-scan PRIVATE m)
  endif()
  add_test(NAME master-mix-echo-tests COMMAND echo-scan --selftest)
endif()

# ---------------------------------------------------------------------------
# Plugin (needs the OBS SDK, see
# https://github.com/obsproject/obs-studio/wiki/Install-Instructions)
#
# Point CMake at the OBS SDK via CMAKE_PREFIX_PATH, or use the development
# fallback: -DOBS_SOURCE_DIR=... -DOBS_BIN_DIR=... (see
# cmake/FindObsSdk.cmake). Without an SDK only the unit tests above are built.
# ---------------------------------------------------------------------------
find_package(ObsSdk)

if(NOT ObsSdk_FOUND)
  message(STATUS
    "OBS SDK not found: building the unit tests only (see INSTALL.md for the SDK setup).")
  return()
endif()

if(ENABLE_FRONTEND_API AND NOT TARGET OBS::obs-frontend-api)
  message(FATAL_ERROR "obs-frontend-api not available (ENABLE_FRONTEND_API is ON)")
endif()

if(ENABLE_QT)
  find_package(Qt6 REQUIRED COMPONENTS Core Widgets)
endif()

# ---------------------------------------------------------------------------
# Plugin target
# ---------------------------------------------------------------------------
if(WIN32)
  set(MASTER_MIX_OUTPUT_SRC src/master-mix-output-win.c)
elseif(APPLE)
  set(MASTER_MIX_OUTPUT_SRC src/master-mix-output-null.c)
elseif(UNIX)
  # Linux & other Unix: PulseAudio / PipeWire (pulse compatibility layer)
  set(MASTER_MIX_OUTPUT_SRC src/master-mix-output-pulse.c)
else()
  set(MASTER_MIX_OUTPUT_SRC src/master-mix-output-null.c)
endif()

add_library(master-audio-mix MODULE
  src/plugin-main.c
  src/master-mix.h
  src/master-mix.c
  src/master-mix-cycle.h
  src/master-mix-cycle.c
  src/master-mix-device.h
  src/master-mix-device.c
  src/master-mix-trim.h
  src/master-mix-trim.c
  src/master-mix-dsp.h
  src/master-mix-dsp.c
  src/master-mix-loudness.h
  src/master-mix-loudness.c
  src/master-mix-compress.h
  src/master-mix-compress.c
  src/master-mix-duck.h
  src/master-mix-duck.c
  src/master-mix-stream.h
  src/master-mix-stream.c
  src/master-mix-eq.h
  src/master-mix-eq.c
  src/master-mix-preset.h
  src/master-mix-preset.c
  src/master-mix-track.h
  src/master-mix-track.c
  src/master-mix-ring.h
  src/master-mix-ring.c
  src/master-mix-wav.h
  src/master-mix-wav.c
  src/master-mix-recorder.h
  src/master-mix-recorder.c
  src/master-mix-output.h
  src/obs-ring-buffer.h
  ${MASTER_MIX_OUTPUT_SRC}
  src/master-mix-source.c
  src/master-mix-dock.cpp
  src/master-mix-timer.h
  src/master-mix-timer.cpp
)

target_compile_features(master-audio-mix PRIVATE c_std_11 cxx_std_17)

target_compile_definitions(master-audio-mix PRIVATE
  MASTER_MIX_VERSION="${MASTER_MIX_VERSION}"
)

target_include_directories(master-audio-mix PRIVATE src)

target_link_libraries(master-audio-mix PRIVATE OBS::libobs)

if(ENABLE_FRONTEND_API)
  target_link_libraries(master-audio-mix PRIVATE OBS::obs-frontend-api)
endif()

if(ENABLE_QT)
  target_link_libraries(master-audio-mix PRIVATE Qt6::Core Qt6::Widgets)
endif()

if(WIN32)
  # CoCreateInstance / CoTaskMemFree for the WASAPI device output
  target_link_libraries(master-audio-mix PRIVATE ole32)
  # pthread_mutex_t is used directly; OBS ships w32-pthreads.dll for this
  if(TARGET OBS::w32-pthreads)
    target_link_libraries(master-audio-mix PRIVATE OBS::w32-pthreads)
  endif()
elseif(UNIX AND NOT APPLE)
  find_library(PULSEAUDIO_LIBRARY NAMES pulse libpulse REQUIRED)
  target_link_libraries(master-audio-mix PRIVATE ${PULSEAUDIO_LIBRARY})
endif()

set_target_properties(master-audio-mix PROPERTIES
  PREFIX ""
  OUTPUT_NAME "master-audio-mix"
  CXX_VISIBILITY_PRESET hidden
  VISIBILITY_INLINES_HIDDEN YES
  C_VISIBILITY_PRESET hidden
)

if(MSVC)
  # /WX mirrors -Werror in the Linux build: the plugin compiles warning-free at
  # /W4, so a new warning is a build failure rather than log noise. Headers
  # pulled in through imported targets (libobs, obs-frontend-api, Qt) arrive as
  # SYSTEM includes and are exempt, so this only judges this project's code.
  target_compile_options(master-audio-mix PRIVATE /W4 /WX)
else()
  target_compile_options(master-audio-mix PRIVATE -Wall -Wextra)
endif()

if(MINGW)
  # libobs headers use a few MSVC intrinsics without guards; supply
  # MinGW equivalents (see src/msvc-intrinsics.h).
  target_compile_options(master-audio-mix PRIVATE
    "-include${CMAKE_CURRENT_SOURCE_DIR}/src/msvc-intrinsics.h")
endif()

# ---------------------------------------------------------------------------
# Install
#
# OBS 33 moved third-party plugins to one machine-wide layout
# (https://obsproject.com/kb/legacy-plugin-developer-info):
#
#   <obs>\plugins\<name>\<name>.dll
#   <obs>\plugins\<name>\data\*
#
# which is C:\ProgramData\obs-studio\plugins\<name>\ for a normal install
# and <portable root>\plugins\<name>\ in portable mode. The old
# obs-plugins\64bit + data\obs-plugins\<name> split is legacy: OBS 33 still
# loads it, but only until 34.0.
#
# Install with the plugin directory as prefix, e.g.
#   cmake --install build --prefix <prefix>/master-audio-mix
# ---------------------------------------------------------------------------
install(TARGETS master-audio-mix
  RUNTIME DESTINATION "."
  LIBRARY DESTINATION "."
)

# GPL-2.0-or-later: every package that carries the module ships the licence
# text next to it. The Windows zip and the installer are built from this
# install tree, and release.yml copies the same file into the Linux tarball -
# the checkout copy is the one source.
install(FILES LICENSE DESTINATION ".")

install(DIRECTORY data/
  DESTINATION "data"
  # The template manifest.json is generated from, not a shipped file.
  PATTERN "manifest.json.in" EXCLUDE
)

install(FILES "${CMAKE_CURRENT_BINARY_DIR}/data/manifest.json"
  DESTINATION "data"
)
