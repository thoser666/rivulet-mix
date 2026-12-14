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
# Two pins, not one
# -----------------
# The base image is pinned by tag and digest, so Docker pulls that exact image
# even though `latest` keeps moving, and the package repositories are pinned
# to the same day in the Arch Linux Archive, so `pacman -Syu` below cannot
# install a package newer than the base image shipped. A rebuild therefore
# starts from the same filesystem and installs the same package bytes as the
# last one - the OBS the plugin is built against included.
#
# To move the pin, move both halves in one commit:
#
#   docker pull archlinux:latest
#   docker image inspect --format '{{index .RepoDigests 0}}' archlinux:latest
#
# That prints `archlinux@sha256:<digest>`; find the matching dated tag
# (base-YYYYMMDD.0.NNNNNN, same digest) on hub.docker.com/_/archlinux and
# write the tag and the digest into the FROM line below. The date in the tag is
# the day the image was built, not the day this file changed. Then set
# ARCH_SNAPSHOT below to that same day: the archive of that day is the
# repository state the image was built from, so `pacman -Syu` only adds the
# packages listed here - one day, not two. docker/run.sh checks the two dates
# before every build and refuses a Dockerfile where they disagree.
#
#   https://archive.archlinux.org/repos/YYYY/MM/DD/
#
# The archive keeps every day and the signatures of its packages, so a build
# from today and a build in a year install the same packages. The price is the
# other direction: a security fix or a new OBS release reaches this image only
# when someone moves both pins, on purpose.
FROM archlinux:base-20261206.0.635019@sha256:7ce4d7b3fadf988721f261c0905557907eaa30f6edc3ada279b0515cdfe567bc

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

# The repository snapshot the install below reads. Must equal the date in the
# FROM tag above; docker/run.sh refuses a build where the two disagree.
ARG ARCH_SNAPSHOT=2026/12/06

# One server, one day: the mirrorlist is rewritten instead of extended, so no
# mirror that carries today's packages can be used. `$repo` and `$arch` stay
# literal - they are pacman's placeholders, not shell variables.
RUN printf 'Server=https://archive.archlinux.org/repos/%s/$repo/os/$arch\n' \
      "$ARCH_SNAPSHOT" > /etc/pacman.d/mirrorlist \
 && pacman -Syu --noconfirm --needed --disable-download-timeout \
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
