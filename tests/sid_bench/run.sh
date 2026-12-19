#!/usr/bin/env bash
# Builds the SID benchmark with the firmware's ARM toolchain and Release flags, and runs it bare metal on QEMU's
# Cortex-A9 (vexpress-a9) with -icount shift=0, so its cycle counter counts instructions. See README.md.
#
# Environment:
#   TOOLCHAIN  the arm-none-eabi-gcc bin directory (default: the repo's toolchain/current)
#   QEMU       qemu-system-arm (default: the one on PATH)
#   BUILD      where to build and write the .wav files (default: build/sid_bench)
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
TOOLCHAIN="${TOOLCHAIN:-$ROOT/toolchain/current/arm-none-eabi-gcc/bin}"
QEMU="${QEMU:-qemu-system-arm}"
BUILD="${BUILD:-$ROOT/build/sid_bench}"

# reSID 0.16, as https://github.com/simonowen/resid has it; argon as lib/CMakeLists.txt pins it
RESID_COMMIT=65248e7eb30e037b51ffb061374b3dbd3811308c
# reSIDfp (libresidfp), December 2026
RESIDFP_COMMIT=17c9c06b674398b695a1b3afbeaf1ff1eae73949
ARGON_COMMIT=4b8efc4f4f21595d454e415fb619dd91223c0400

fetch() { # url commit dir
	if [ ! -d "$3/.git" ]; then
		git clone -q "$1" "$3"
	fi
	git -C "$3" checkout -q "$2"
}

mkdir -p "$BUILD/obj" "$BUILD/wav"
fetch https://github.com/simonowen/resid "$RESID_COMMIT" "$BUILD/resid"
fetch https://github.com/stellar-aria/argon "$ARGON_COMMIT" "$BUILD/argon"
fetch https://github.com/libsidplayfp/libresidfp "$RESIDFP_COMMIT" "$BUILD/residfp"
# reSIDfp's configure-time header, and two changes for this toolchain (bare_threads.h says why):
# its table-building threads run on bare_thread, and ZeroOrderResampler::input() takes int32_t as the class it
# overrides does (as int, it doesn't override where int32_t is long, as here)
FP="$BUILD/residfp/src"
git -C "$BUILD/residfp" checkout -q -- .
sed -e 's/@RESIDFP_BRANCH_HINTS@/1/; s/@HAVE_BUILTIN_EXPECT@/1/; s/@PACKAGE_VERSION@/bench/' \
	-e 's/@RESIDFP_INLINING@/1/; s/@RESIDFP_INLINE@/inline/' "$FP/siddefs-fp.h.in" >"$FP/siddefs-fp.h"
sed -i.orig 's/using sidThread = std::thread;/using sidThread = bare_thread;/' \
	"$FP/FilterModelConfig6581.cpp" "$FP/FilterModelConfig8580.cpp"
sed -i.orig 's/bool input(int sample) override/bool input(int32_t sample) override/' "$FP/resample/ZeroOrderResampler.h"

CXX="$TOOLCHAIN/arm-none-eabi-g++"
CPU=(-mcpu=cortex-a9 -mfpu=neon -mfloat-abi=hard -mthumb)
# The firmware's Release options (CMakeLists.txt), less those for debugging and the linker's sections
FLAGS=("${CPU[@]}" -O2 -fsplit-loops -funswitch-loops -fno-inline-functions -ffast-math -fsigned-char
	-fno-rtti -fno-use-cxa-atexit -fno-threadsafe-statics -flto -flto-partition=none -Wno-psabi)

objects=()
# reSID's sources, its own C++ dialect. -Dprotected=public: see resid_bench.cpp
for source in sid voice wave envelope filter extfilt pot version \
	wave6581_PST wave6581_PS_ wave6581_P_T wave6581__ST wave8580_PST wave8580_PS_ wave8580_P_T wave8580__ST; do
	"$CXX" "${FLAGS[@]}" -std=gnu++17 -w -Dprotected=public -DVERSION='"0.16"' \
		-c "$BUILD/resid/$source.cc" -o "$BUILD/obj/resid_$source.o"
	objects+=("$BUILD/obj/resid_$source.o")
done
"$CXX" "${FLAGS[@]}" -std=gnu++23 -Dprotected=public -I"$BUILD/resid" \
	-c "$HERE/resid_bench.cpp" -o "$BUILD/obj/resid_bench.o"
objects+=("$BUILD/obj/resid_bench.o")

# reSIDfp's sources, and its half of the benchmark
for source in Dac EnvelopeGenerator ExternalFilter Filter Filter6581 Filter8580 FilterModelConfig \
	FilterModelConfig6581 FilterModelConfig8580 Integrator6581 Integrator8580 OpAmp SID Spline State \
	WaveformCalculator WaveformGenerator resample/SincResampler; do
	"$CXX" "${FLAGS[@]}" -std=gnu++17 -w -I"$FP" -include "$HERE/bare_threads.h" \
		-c "$FP/$source.cpp" -o "$BUILD/obj/residfp_$(basename "$source").o"
	objects+=("$BUILD/obj/residfp_$(basename "$source").o")
done
"$CXX" "${FLAGS[@]}" -std=gnu++23 -I"$FP" -include "$HERE/bare_threads.h" \
	-c "$HERE/residfp_bench.cpp" -o "$BUILD/obj/residfp_bench.o"
objects+=("$BUILD/obj/residfp_bench.o")

# The VA and SID engines and the driver
INCLUDES=(-I"$ROOT/src" -I"$ROOT/src/deluge" -I"$BUILD/argon/include")
for source in "$HERE/va_bench.cpp" "$HERE/sid_engine_bench.cpp" "$HERE/main.cpp" \
	"$ROOT/src/dsp/fixed/osc/analog/part.cpp" "$ROOT/src/dsp/fixed/osc/sid/oscillator.cpp" \
	"$ROOT/src/dsp/fixed/osc/sid/waves.cpp" "$ROOT/src/dsp/fixed/osc/sid/combined_waves.cpp" \
	"$ROOT/src/deluge/dsp/filter/sid_filter.cpp" "$ROOT/src/deluge/dsp/filter/filter.cpp"; do
	name="$(basename "$source" .cpp)"
	"$CXX" "${FLAGS[@]}" -std=gnu++23 "${INCLUDES[@]}" -c "$source" -o "$BUILD/obj/$name.o"
	objects+=("$BUILD/obj/$name.o")
done

"$CXX" "${FLAGS[@]}" --specs=aprofile-ve.specs "${objects[@]}" -o "$BUILD/sid_bench.elf"

# Semihosting writes the .wav files to QEMU's working directory
cd "$BUILD/wav"
"$QEMU" -M vexpress-a9 -m 1G -nographic -monitor none -serial none -icount shift=0 \
	-semihosting-config enable=on,target=native -kernel "$BUILD/sid_bench.elf"
echo
echo "audio: $BUILD/wav"
