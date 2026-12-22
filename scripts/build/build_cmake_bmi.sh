#!/usr/bin/env bash
# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
#
# Builds the CMake that the local sccache mode (DELUGE_COMPILE_CACHE=sccache, cmake/compile_cache.cmake) needs: CMake
# v4.5.1 with cmake-bmi-name-relative.patch, which names a module unit's BMI by its path relative to the top source
# directory instead of its absolute path, so two checkouts of one commit name their BMIs alike and share cached
# importer objects. Its version reads 4.5.1-deluge-bmi, which the sccache mode checks for. CI never uses it.
#
# Usage: scripts/build/build_cmake_bmi.sh [prefix]    (prefix: ~/.local/opt/cmake-deluge-bmi by default)
# Then configure with <prefix>/bin/cmake, or let `./dbt` find it there when DELUGE_COMPILE_CACHE=sccache.
set -euo pipefail

version=v4.5.1
prefix=${1:-$HOME/.local/opt/cmake-deluge-bmi}
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
work=${XDG_CACHE_HOME:-$HOME/.cache}/deluge/cmake-deluge-bmi
jobs=${CMAKE_BUILD_PARALLEL_LEVEL:-$(nproc)}

if [[ ! -d $work/src/.git ]]; then
	rm -rf "$work/src"
	git clone --quiet --depth 1 --branch "$version" https://gitlab.kitware.com/cmake/cmake.git "$work/src"
fi
git -C "$work/src" checkout --quiet --force "$version"
git -C "$work/src" clean --quiet -fdx
git -C "$work/src" apply "$here/cmake-bmi-name-relative.patch"
# The version reads 4.5.1-deluge-bmi (git's commit and dirty marks left out).
sed -i 's/^  "${CMake_VERSION_MAJOR}.${CMake_VERSION_MINOR}.${CMake_VERSION_PATCH}")$/&\nstring(APPEND CMake_VERSION "-deluge-bmi")/' \
	"$work/src/Source/CMakeVersion.cmake"
grep -q 'deluge-bmi' "$work/src/Source/CMakeVersion.cmake"

cmake -S "$work/src" -B "$work/build" -G Ninja \
	-DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF \
	-DCMake_VERSION_NO_GIT=ON \
	-DCMAKE_INSTALL_PREFIX="$prefix"
cmake --build "$work/build" -j "$jobs"
cmake --install "$work/build"
"$prefix/bin/cmake" --version | head -n 1
