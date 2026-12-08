# Reproducible Linux checks for the plugin, linked against the *current* OBS.
#
# The source tree is bind-mounted at /src at run time, so editing the code does
# not need a rebuild - only this file does.
#
# Why Arch and not Ubuntu
# -----------------------
# Ubuntu 24.04 (the CI runner) ships libobs-dev 30.0.2, which is what the
# hosted jobs link against. That is fine for "does it still build against the
# oldest supported OBS", but it means the >= 33 code paths (monitoring API,
# plugin layout) were only ever compiled by the Windows job. This image exists
# to answer the other question: does the plugin build, link and run against the
# OBS release people actually install today?
#
# Arch's obs-studio package is the current upstream release (33.0.3 at the time
# of writing) and, unlike the official OBS .deb/PPA, ships what a plugin build
# needs in the same package: /usr/include/obs plus the libobs and
# obs-frontend-api CMake config packages, and the obs binary the headless
# PulseAudio test runs. No source build, no separate SDK download, and the
# version the plugin links against is the same one that runs it.
#
# The base image is rolling, so `docker build` may pick up a newer OBS than the
# last run; the entrypoint prints the SDK version it found for exactly that
# reason.
FROM archlinux:latest

# Toolchain for the plugin + the runtime the headless test needs:
#   obs-studio   headers, CMake configs, libobs, obs-frontend-api and the
#                obs binary (Qt6 and libpulse come in as dependencies)
#   qt6-base     the dock's Qt6 Core/Widgets for find_package(Qt6)
#   libpulse     PulseAudio headers for src/master-mix-output-pulse.c
#   pulseaudio   a private daemon for the test; pactl lives in this package
#   xorg-server-xvfb + xorg-xauth   the X display OBS renders into
#   mesa         llvmpipe, so OBS can create its OpenGL context without a GPU
#   simde        libobsConfig.cmake does find_dependency(SIMDe); Arch keeps the
#                headers in their own package (Arch's obs-studio bundles them
#                into libobs but the installed CMake config still demands
#                them), so building against that config needs it too
#   perl         the locale key check (.github/scripts/check-locale.pl); it is
#                in base-devel's dependency chain today, but the image is the
#                thing that runs it, so it is named here
RUN pacman -Syu --noconfirm --needed \
      base-devel \
      cmake \
      ninja \
      pkgconf \
      obs-studio \
      simde \
      qt6-base \
      libpulse \
      pulseaudio \
      xorg-server-xvfb \
      xorg-xauth \
      mesa \
      perl \
 && pacman -Scc --noconfirm

# OBS runs as an unprivileged user here, the same way it runs on a desktop; a
# Linux host then does not get root-owned files from the bind-mounted build.
RUN useradd --create-home --uid 1000 --shell /bin/bash builder

COPY docker/entrypoint.sh /usr/local/bin/master-mix-checks.sh
RUN chmod 0755 /usr/local/bin/master-mix-checks.sh

USER builder
WORKDIR /src

ENTRYPOINT ["/usr/local/bin/master-mix-checks.sh"]
CMD ["all"]
