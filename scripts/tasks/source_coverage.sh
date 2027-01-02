#!/usr/bin/env bash
# Source coverage of the host app, for one coverage profile (scripts/tasks/coverage_profiles/).
#
# usage: scripts/tasks/source_coverage.sh <profile> [out-dir]    (default build/coverage/<profile>)
#
# Builds golden_vt_render with clang source coverage on the C++ app: the build products golden-vt-render-cov and
# host-app-cov (scripts/tasks/test_builds.py), in their own trees under build/coverage, shared by every profile and by
# `./dbt test --record-reach`. Then it plays the profile's runs (its `run`), each
# profiling into a pool under out-dir/profraw/<pool>/, and reports every pool the profile names (its POOLS) on its own:
#   out-dir/<pool>/report.txt     llvm-cov report per function, for the profile's files
#   out-dir/<pool>/show/          llvm-cov show --show-branches=count for the same files
#   out-dir/<pool>/summary.md     line and branch coverage of the profile's functions, and every branch side no run took
#   out-dir/runs.log              the runs' output, where the profile writes one
#
# Coverage shows what ran, never that its effect was compared with anything; the profile's runs decide what a count
# means. COVERAGE_STEPS picks the steps (default "build run report"), COVERAGE_JOBS the build's jobs (default 8). The
# build uses the clang the test trees use, and llvm-profdata and llvm-cov come from the same LLVM (DELUGE_LLVM_ROOT's
# when set). The trees and out-dir are this script's own: `./dbt test --clean` leaves them.
set -euo pipefail

root=$(git -C "$(dirname "$0")" rev-parse --show-toplevel)
cd "$root"
profile=${1:?usage: scripts/tasks/source_coverage.sh <profile> [out-dir]}
out=$(realpath -m "${2:-build/coverage/$profile}")
steps=${COVERAGE_STEPS:-build run report}
tree="$root/build/coverage/host-app"
target="$root/build/coverage/target"
binary="$target/harness/golden_vt_render"
profdata=$(python3 -c 'import sys; sys.path.insert(0, "scripts/tasks"); import llvm_root; print(llvm_root.host_tool("llvm-profdata"))')
llvm_cov=$(python3 -c 'import sys; sys.path.insert(0, "scripts/tasks"); import llvm_root; print(llvm_root.host_tool("llvm-cov"))')

# The files reported and the pools, from source_coverage.py.
mapfile -t files < <(python3 scripts/tasks/source_coverage.py files "$profile")
mapfile -t pools < <(python3 scripts/tasks/source_coverage.py pools "$profile")

# A failure inside the substitutions above does not trip set -e, and an empty files list makes llvm-cov report the
# whole binary.
for list in files pools; do
	declare -n ref="$list"
	(( ${#ref[@]} )) || { echo "source_coverage.sh: source_coverage.py gave an empty $list list for $profile" >&2; exit 1; }
	unset -n ref
done

mkdir -p "$out"

if [[ " $steps " == *" build "* ]]; then
	CMAKE_BUILD_PARALLEL_LEVEL="${COVERAGE_JOBS:-8}" python3 scripts/tasks/test_builds.py build golden-vt-render-cov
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
		find "$out/profraw/$pool" -name '*.profraw' -print0 | xargs -0 "$profdata" merge -sparse -o "$dir/merged.profdata"
		# The coverage mapping's names are relative to the tree (the compile cache's relative-path launcher): llvm-cov
		# reads them from there, and matches the files named below against them.
		cov=(-instr-profile="$dir/merged.profdata" -compilation-dir="$tree" -Xdemangler=llvm-cxxfilt)
		"$llvm_cov" report "$binary" "${cov[@]}" -show-functions "${files[@]}" >"$dir/report.txt"
		rm -rf "$dir/show"
		"$llvm_cov" show "$binary" "${cov[@]}" --show-branches=count --show-line-counts-or-regions -format=text \
			-output-dir="$dir/show" "${files[@]}"
		"$llvm_cov" export "$binary" -instr-profile="$dir/merged.profdata" -compilation-dir="$tree" -skip-expansions \
			"${files[@]}" >"$dir/export.json"
		python3 scripts/tasks/source_coverage.py report "$profile" "$dir/export.json" >"$dir/summary.md"
		echo "coverage ($pool): $dir/summary.md, $dir/report.txt, $dir/show/"
	done
fi
