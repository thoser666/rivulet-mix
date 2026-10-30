cmake_minimum_required(VERSION 3.22)

project(master-audio-mix VERSION 1.0.0 LANGUAGES C CXX)

# ---------------------------------------------------------------------------
# Options
# ---------------------------------------------------------------------------
option(ENABLE_FRONTEND_API "Use obs-frontend-api for UI functionality" ON)
option(ENABLE_QT "Use Qt functionality" ON)
option(MASTER_MIX_BUILD_TESTS "Build the DSP unit tests" ON)

# ---------------------------------------------------------------------------
# Dependencies (OBS SDK, see https://github.com/obsproject/obs-studio/wiki/Install-Instructions)
# Point CMake at the OBS SDK via CMAKE_PREFIX_PATH, or use the development
# fallback: -DOBS_SOURCE_DIR=... -DOBS_BIN_DIR=... (see cmake/FindLibObs.cmake).
# ---------------------------------------------------------------------------
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
find_package(ObsSdk REQUIRED)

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
  src/master-mix-dsp.h
  src/master-mix-dsp.c
  src/master-mix-output.h
  ${MASTER_MIX_OUTPUT_SRC}
  src/master-mix-source.c
  src/master-mix-dock.cpp
)

target_compile_features(master-audio-mix PRIVATE c_std_11 cxx_std_17)

target_compile_definitions(master-audio-mix PRIVATE
  MASTER_MIX_VERSION="${PROJECT_VERSION}"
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
  target_compile_options(master-audio-mix PRIVATE /W4)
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

install(DIRECTORY data/
  DESTINATION "data"
)

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
if(MASTER_MIX_BUILD_TESTS)
  enable_testing()
  add_executable(master-mix-dsp-tests
    src/master-mix-dsp.c
    tests/test_master_mix_dsp.c
  )
  target_include_directories(master-mix-dsp-tests PRIVATE src)
  target_compile_features(master-mix-dsp-tests PRIVATE c_std_11)
  if(MSVC)
    target_compile_options(master-mix-dsp-tests PRIVATE /W4)
  else()
    target_compile_options(master-mix-dsp-tests PRIVATE -Wall -Wextra)
  endif()
  find_package(Threads REQUIRED)
  add_test(NAME master-mix-dsp-tests COMMAND master-mix-dsp-tests)

# Edge case DSP tests
  add_executable(master-mix-dsp-edge-tests
    src/master-mix-dsp.c
    tests/test_master_mix_dsp_edge.c
  )
  target_include_directories(master-mix-dsp-edge-tests PRIVATE src)
  target_compile_features(master-mix-dsp-edge-tests PRIVATE c_std_11)
  if(MSVC)
    target_compile_options(master-mix-dsp-edge-tests PRIVATE /W4)
  else()
    target_compile_options(master-mix-dsp-edge-tests PRIVATE -Wall -Wextra)
  endif()
  find_package(Threads REQUIRED)
  add_test(NAME master-mix-dsp-edge-tests COMMAND master-mix-dsp-edge-tests)

  # Timestamp arithmetic for feeding the bus into OBS (header-only, no OBS
  # dependency). Guards the invariants that keep OBS from growing its audio
  # buffering - see src/master-mix-ts.h.
  add_executable(master-mix-ts-tests
    tests/test_master_mix_ts.c
  )
  target_include_directories(master-mix-ts-tests PRIVATE src)
  target_compile_features(master-mix-ts-tests PRIVATE c_std_11)
  if(MSVC)
    target_compile_options(master-mix-ts-tests PRIVATE /W4)
  else()
    target_compile_options(master-mix-ts-tests PRIVATE -Wall -Wextra)
  endif()
  add_test(NAME master-mix-ts-tests COMMAND master-mix-ts-tests)
endif()
