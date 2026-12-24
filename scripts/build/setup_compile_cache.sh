#!/usr/bin/env bash
# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
#
# Sets up the local sccache mode (docs/dev/compile_cache.md) for this user, and is safe to run again:
#   1. checks sccache is on the PATH;
#   2. builds the patched CMake with build_cmake_bmi.sh, unless DELUGE_CMAKE_BMI (~/.local/opt/cmake-deluge-bmi by
#      default) already holds it;
#   3. adds DELUGE_COMPILE_CACHE=sccache to the shell profile (zsh: ~/.zshenv, which every zsh reads, scripts and
#      tools' shells included; bash: ~/.bashrc), unless it is there;
#   4. with --configure, reconfigures this checkout's device build (`./dbt configure`) and each of its host and test
#      trees in build/ in the new mode.
#
# Usage: scripts/build/setup_compile_cache.sh [--configure] [profile]
# A shell already running before this reads its profile again with `export DELUGE_COMPILE_CACHE=sccache` (or a new
# shell).
set -euo pipefail

configure=""
profile=""
for arg in "$@"; do
	case $arg in
	--configure) configure=1 ;;
	*) profile=$arg ;;
	esac
done

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
root=$(cd "$here/../.." && pwd)
prefix=${DELUGE_CMAKE_BMI:-$HOME/.local/opt/cmake-deluge-bmi}

if ! command -v sccache >/dev/null; then
	echo "setup_compile_cache: install sccache (0.19 or newer) first" >&2
	exit 1
fi

if "$prefix/bin/cmake" --version 2>/dev/null | grep -q -- '-deluge-bmi'; then
	echo "patched CMake: $("$prefix/bin/cmake" --version | head -n 1) in $prefix"
else
	echo "patched CMake: building into $prefix"
	"$here/build_cmake_bmi.sh" "$prefix"
fi

if [[ -z $profile ]]; then
	case ${SHELL##*/} in
	zsh) profile=$HOME/.zshenv ;;
	*) profile=$HOME/.bashrc ;;
	esac
fi
if grep -q '^export DELUGE_COMPILE_CACHE=' "$profile" 2>/dev/null; then
	echo "profile: $profile already sets DELUGE_COMPILE_CACHE"
else
	{
		echo
		echo "# The Deluge firmware's trees compile through sccache, shared between worktrees (docs/dev/compile_cache.md)."
		echo "export DELUGE_COMPILE_CACHE=sccache"
	} >>"$profile"
	echo "profile: added DELUGE_COMPILE_CACHE=sccache to $profile"
fi

if [[ -n $configure ]]; then
	# A linked worktree's .git is a file, which dbt's submodule sync refuses.
	if [[ -f $root/.git ]]; then export DBT_NO_SYNC=1; fi
	(cd "$root" && DELUGE_COMPILE_CACHE=sccache ./dbt configure)
	# A tree keeps the CMake that configured it, even when a build re-runs its configure, so each host and test tree is
	# configured again here with the patched one. The include check's trees are left out: it configures them on every
	# run and never builds them.
	for cache in "$root"/build/*/CMakeCache.txt; do
		[[ -f $cache ]] || continue
		tree=$(dirname "$cache")
		case ${tree##*/} in includes-*) continue ;; esac
		source_dir=$(sed -n 's/^CMAKE_HOME_DIRECTORY:INTERNAL=//p' "$cache")
		log=$(DELUGE_COMPILE_CACHE=sccache "$prefix/bin/cmake" -S "$source_dir" -B "$tree")
		echo "${tree#"$root"/}: $(sed -n 's/^-- Compile cache: //p' <<<"$log")"
	done
fi
echo "A shell started before this needs: export DELUGE_COMPILE_CACHE=sccache"
