#!/usr/bin/env bash
#
# Differential DSP test: build the portable DSP primitives twice — native ARM/NEON (Cortex-A9,
# under qemu, taking the `#if defined(__arm__)` asm fast paths) and the host x86 fallback (the
# `#else` portable branch the host-sim/SIMDe build uses) — and diff the outputs. They must be
# byte-identical; any difference is a host-portability bug.
#
# Requires: clang, arm-linux-gnueabihf-g++ (for its /usr/arm-linux-gnueabihf sysroot) and qemu-arm.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
# Test source selectable as $1 (default dsp_diff.cpp); extra sources to compile
# in (e.g. a table definition) follow.
src="$here/${1:-dsp_diff}.cpp"
shift || true
extra_srcs=("$@")
out="$(mktemp -d)"
trap 'rm -rf "$out"' EXIT

# Match the firmware/host builds: C++23, signed char. Test at -O0 and -O2 (catches
# optimisation-dependent divergence, e.g. UB the optimiser exploits differently). tests/ is an
# include root too, so a test header is named by its path there ("unit/dsp/raw_words.h").
common=(-std=gnu++23 -fsigned-char -I "$root/src/deluge" -I "$root/src" -I "$root/tests")

# argon (vendored via the host-app build's FetchContent, the `host-app` product this
# entry declares) for tests touching the vectorised DSP. On x86 its <arm/neon.h>
# backend maps to SIMDe portable mode, mirroring src/platform/host/CMakeLists.txt; the ARM build
# uses the real <arm_neon.h>.
argon_inc="$root/build/host-app/_deps/argon-src/include"
if [[ -d $argon_inc ]]; then
	common+=(-I "$argon_inc")
fi
# /usr/include/simde holds arm/neon.h (the SIMDe NEON impl); src/platform/host/compat maps
# <arm_neon.h> includes onto it. Mirrors src/platform/host/CMakeLists.txt's x86 configuration.
host_flags=(-m32 -msse2 -mfpmath=sse)
if [[ -d /usr/include/simde/arm ]]; then
	host_flags+=(-DSIMDE_NO_NATIVE -I /usr/include/simde -I "$root/src/platform/host/compat")
fi

# clang, as the firmware is built with. The ARM build targets Linux, so it takes the C library and libstdc++ from the
# GCC cross toolchain's sysroot (as cmake/arm-linux-clang.cmake does). An ARM_CXX of your own takes no extra flags.
host_cxx="${HOST_CXX:-clang++}"
if [[ -n "${ARM_CXX:-}" ]]; then
	arm_cxx=("$ARM_CXX")
else
	arm_cxx=(clang++ --target=arm-linux-gnueabihf --sysroot=/usr/arm-linux-gnueabihf --gcc-toolchain=/usr)
fi
qemu="${QEMU:-qemu-arm}"
qemu_args=(-L /usr/arm-linux-gnueabihf -cpu cortex-a9)

status=0
for opt in -O0 -O2; do
	echo "=== optimisation $opt ==="

	# The sources import std: std built for each compile's own compiler and flags.
	host=("$host_cxx" "${host_flags[@]}" "$opt" "${common[@]}")
	arm=("${arm_cxx[@]}" -mcpu=cortex-a9 -mfpu=neon -mfloat-abi=hard "$opt" "${common[@]}")
	mapfile -t host_std < <(python3 "$root/scripts/std_module_flags.py" -- "${host[@]}")
	mapfile -t arm_std < <(python3 "$root/scripts/std_module_flags.py" -- "${arm[@]}")
	if [[ ${#host_std[@]} -eq 0 || ${#arm_std[@]} -eq 0 ]]; then
		echo "std did not build for one of the compiles" >&2
		exit 1
	fi

	# Host (x86, 32-bit to match the sim ABI) — uses the portable/SIMDe branch.
	"${host[@]}" "${host_std[@]}" "$src" "${extra_srcs[@]}" -o "$out/host"

	# ARM Cortex-A9 with NEON — uses the #if defined(__arm__) asm. Dynamic link; qemu's -L
	# sysroot resolves the arm libstdc++/libc at run time.
	"${arm[@]}" "${arm_std[@]}" "$src" "${extra_srcs[@]}" -o "$out/arm"

	"$out/host" >"$out/host.txt"
	"$qemu" "${qemu_args[@]}" "$out/arm" >"$out/arm.txt"

	if diff -q "$out/host.txt" "$out/arm.txt" >/dev/null; then
		echo "  MATCH ($(wc -l <"$out/host.txt") lines)"
	else
		status=1
		nlines=$(diff "$out/host.txt" "$out/arm.txt" | grep -c '^[<>]' || true)
		echo "  DIVERGENCE: $nlines differing output lines. First few:"
		diff "$out/host.txt" "$out/arm.txt" | head -12 | sed 's/^/    /'
	fi
done

if [[ $status -eq 0 ]]; then
	echo "ALL MATCH — host portable DSP primitives are bit-identical to native NEON."
else
	echo "FAILED — host divergence(s) above."
fi
exit $status
