#!/bin/bash
# Builds libFuzzer for the tests' 32-bit target, from LLVM's source, for a clang which has none of its own for it
# (FUZZING.md): e.g. an arm64 Linux VM which runs the i386 tests under qemu-user.
#
#   build_libfuzzer.sh DIR [LLVM_VERSION] [CLANG]     # writes DIR/libFuzzer-i686.a
#
# 64-bit file offsets: under qemu-user, a 32-bit readdir() of a 64-bit host's directory overflows, and libFuzzer would
# find its corpus directories empty.
set -euo pipefail
dir=${1:?usage: build_libfuzzer.sh DIR [LLVM_VERSION] [CLANG]}
version=${2:-19.1.1}
clang=${3:-clang++-${version%%.*}}
mkdir -p "$dir/src" "$dir/obj"
archive="$dir/compiler-rt-$version.src.tar.xz"
if [ ! -f "$archive" ]; then
	curl -sSLf -o "$archive" \
		"https://github.com/llvm/llvm-project/releases/download/llvmorg-$version/compiler-rt-$version.src.tar.xz"
fi
tar -xJf "$archive" -C "$dir/src" "compiler-rt-$version.src/lib/fuzzer"
for source in "$dir/src/compiler-rt-$version.src/lib/fuzzer/"Fuzzer*.cpp; do
	"$clang" --target=i686-linux-gnu -O2 -g -std=c++17 -fPIC -D_FILE_OFFSET_BITS=64 -D_LARGEFILE64_SOURCE \
		-c "$source" -o "$dir/obj/$(basename "$source" .cpp).o"
done
ar rcs "$dir/libFuzzer-i686.a" "$dir/obj/"*.o
echo "$dir/libFuzzer-i686.a"
