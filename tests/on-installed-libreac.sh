#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Pau Aliagas <linuxnow@gmail.com>
#
# on-installed-libreac.sh [builddir; default build]
# The tests of this repository, on the libreac that is installed: the one entrance for this repository's CI and for
# libreac's, which runs it on the packages of a change before that change is merged. As root on Fedora it installs
# what the tests need and the machine lacks. With no libreac installed, meson fetches libreac's main.
# Exit: 0 passed, 1 the build or a test failed, 2 the tests could not be set up. What ran is in
# <builddir>/meson-logs/testlog.json.
set -uo pipefail
cd "$(dirname "$0")/.." || exit 2
build=${1:-build}
if [ "$(id -u)" = 0 ] && command -v dnf >/dev/null; then
	dnf install -y --setopt=install_weak_deps=False --setopt=retries=10 git gcc meson ninja-build python3 || exit 2
fi
# An installed libreac that does not serve is an error here, never a reason to test another one.
wrap=default
! pkg-config --exists libreac 2>/dev/null || wrap=nofallback
meson setup "$build" --wrap-mode=$wrap && meson compile -C "$build" && meson test -C "$build" --print-errorlogs || exit 1
