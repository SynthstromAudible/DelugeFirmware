#!/usr/bin/env bash
# Source coverage of the host app, for one coverage profile (scripts/tasks/coverage_profiles/).
#
# usage: scripts/tasks/source_coverage.sh <profile> [out-dir]    (default build/coverage/<profile>)
#
# Builds golden_vt_render with clang source coverage on the C++ app, in its own trees (COVERAGE_BUILD_DIR, default
# build/coverage; shared by every profile, since the build does not depend on one), with the test trees' defines, so
# the shipped and test trees keep their flags. Then it plays the profile's runs (its `run`), each
# profiling into a pool under out-dir/profraw/<pool>/, and reports every pool the profile names (its POOLS) on its own:
#   out-dir/<pool>/report.txt     llvm-cov report per function, for the profile's files
#   out-dir/<pool>/show/          llvm-cov show --show-branches=count for the same files
#   out-dir/<pool>/summary.md     line and branch coverage of the profile's functions, and every branch side no run took
#   out-dir/runs.log              the runs' output, where the profile writes one
#
# Coverage shows what ran, never that its effect was compared with anything; the profile's runs decide what a count
# means. COVERAGE_STEPS picks the steps (default "build run report"), COVERAGE_JOBS the build's jobs (default 8). The
# build uses the clang the test trees use; llvm-profdata and llvm-cov must be that clang's version. The trees and
# out-dir are this script's own: `./dbt test --clean` leaves them.
set -euo pipefail

root=$(git -C "$(dirname "$0")" rev-parse --show-toplevel)
cd "$root"
profile=${1:?usage: scripts/tasks/source_coverage.sh <profile> [out-dir]}
out=$(realpath -m "${2:-build/coverage/$profile}")
steps=${COVERAGE_STEPS:-build run report}
# Continuous mode: the harness ends with a bare exit_group syscall (golden_vt_render's hard_exit), so the profile
# runtime's at-exit write never runs; -fprofile-continuous keeps the counters in the profile file as they count.
cov_flags="-fprofile-instr-generate -fprofile-continuous -fcoverage-mapping"
build=$(realpath -m "${COVERAGE_BUILD_DIR:-build/coverage}")
tree="$build/host-app"
target="$build/target"
binary="$target/harness/golden_vt_render"

# The files reported, the pools and golden_vt_render's cargo command, from source_coverage.py.
mapfile -t files < <(python3 scripts/tasks/source_coverage.py files "$profile")
mapfile -t pools < <(python3 scripts/tasks/source_coverage.py pools "$profile")
mapfile -t cargo_build < <(python3 scripts/tasks/source_coverage.py cargo-build)

# A failure inside the substitutions above does not trip set -e, and an empty files list makes llvm-cov report the
# whole binary.
for list in files pools cargo_build; do
	declare -n ref="$list"
	(( ${#ref[@]} )) || { echo "source_coverage.sh: source_coverage.py gave an empty $list list for $profile" >&2; exit 1; }
	unset -n ref
done

mkdir -p "$out" "$build"

if [[ " $steps " == *" build "* ]]; then
	cmake -S src/platform/host -B "$tree" -G Ninja \
		-DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
		-DCMAKE_C_FLAGS="$cov_flags" -DCMAKE_CXX_FLAGS="$cov_flags"
	targets=$(python3 -c 'import sys; sys.path.insert(0, "scripts/tasks"); import test_builds; print(" ".join(test_builds.HOST_APP_TARGETS))')
	# shellcheck disable=SC2086
	ninja -C "$tree" -j "${COVERAGE_JOBS:-8}" $targets
	# clang links, so the coverage flags bring in the profile runtime the objects call.
	linker="$build/clang-profile-link"
	printf '#!/bin/sh\nexec clang %s "$@"\n' "$cov_flags" >"$linker"
	chmod +x "$linker"
	# The build scripts link through it too, and their runs would leave profiles in the source tree.
	LLVM_PROFILE_FILE="$build/build-scripts/%p.profraw" DELUGE_HOSTAPP_BUILD_DIR="$tree" CARGO_TARGET_DIR="$target" \
		CARGO_TARGET_X86_64_UNKNOWN_LINUX_GNU_LINKER="$linker" \
		"${cargo_build[@]}"
fi

if [[ " $steps " == *" run "* ]]; then
	CARGO_TARGET_DIR="$target" DELUGE_HOSTAPP_BUILD_DIR="$tree" BUILD_DIR="$tree" \
		python3 scripts/tasks/source_coverage.py run "$profile" "$binary" "$out"
fi

if [[ " $steps " == *" report "* ]]; then
	for pool in "${pools[@]}"; do
		dir="$out/$pool"
		if ! find "$out/profraw/$pool" -name '*.profraw' -print -quit 2>/dev/null | grep -q .; then
			echo "coverage ($pool): no profiles under $out/profraw/$pool, not reported" >&2
			continue
		fi
		mkdir -p "$dir"
		find "$out/profraw/$pool" -name '*.profraw' -print0 | xargs -0 llvm-profdata merge -sparse -o "$dir/merged.profdata"
		cov=(-instr-profile="$dir/merged.profdata" -Xdemangler=llvm-cxxfilt)
		llvm-cov report "$binary" "${cov[@]}" -show-functions "${files[@]}" >"$dir/report.txt"
		rm -rf "$dir/show"
		llvm-cov show "$binary" "${cov[@]}" --show-branches=count --show-line-counts-or-regions -format=text \
			-output-dir="$dir/show" "${files[@]}"
		llvm-cov export "$binary" -instr-profile="$dir/merged.profdata" -skip-expansions "${files[@]}" >"$dir/export.json"
		python3 scripts/tasks/source_coverage.py report "$profile" "$dir/export.json" >"$dir/summary.md"
		echo "coverage ($pool): $dir/summary.md, $dir/report.txt, $dir/show/"
	done
fi
