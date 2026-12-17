/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#include "bench/memory_cases.h"

#include "bench/opaque.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace deluge::bench {

namespace {

/// The largest case's bytes, plus room for its offsets.
constexpr std::size_t kBufferBytes = 4096 + 64;

alignas(64) std::array<uint8_t, kBufferBytes> g_source{};
alignas(64) std::array<uint8_t, kBufferBytes> g_dest{};

constexpr std::size_t source_offset(Alignment a) {
	return a == Alignment::MISALIGNED ? 16 + 3 : 16;
}
constexpr std::size_t dest_offset(Alignment a) {
	return a == Alignment::MISALIGNED ? 16 + 1 : 16;
}

/// @brief Loads every cache line of the destination's @p bytes into L1 when @p A is RESIDENT: a load allocates the
/// line, and the stores that follow hit it.
template <Alignment A>
void load_destination(std::size_t bytes) {
	if constexpr (A == Alignment::RESIDENT) {
		constexpr std::size_t kLineBytes = 32;
		const volatile uint8_t* const dest = g_dest.data() + dest_offset(A);
		for (std::size_t i = 0; i < bytes; i += kLineBytes) {
			static_cast<void>(dest[i]);
		}
	}
}

void fill_source() {
	for (std::size_t i = 0; i < kBufferBytes; ++i) {
		g_source[i] = static_cast<uint8_t>((i * 131U) + 7U);
	}
}

} // namespace

template <CopyRoutine Routine, std::size_t Bytes, Alignment A>
void CopyCase<Routine, Bytes, A>::setup(std::size_t /*n*/) {
	fill_source();
	load_destination<A>(Bytes);
}

template <CopyRoutine Routine, std::size_t Bytes, Alignment A>
void CopyCase<Routine, Bytes, A>::block(std::size_t n) {
	for (std::size_t i = 0; i < n; ++i) {
		Routine(opaque(g_dest.data() + dest_offset(A)), opaque(g_source.data() + source_offset(A)), opaque(Bytes));
	}
}

template <CopyRoutine Routine, std::size_t Bytes>
void OverlapCase<Routine, Bytes>::setup(std::size_t /*n*/) {
	fill_source();
}

template <CopyRoutine Routine, std::size_t Bytes>
void OverlapCase<Routine, Bytes>::block(std::size_t n) {
	uint8_t* const base = g_source.data() + 16;
	for (std::size_t i = 0; i < n; ++i) {
		Routine(opaque(base + (Bytes / 2)), opaque(base), opaque(Bytes));
	}
}

template <SetRoutine Routine, std::size_t Bytes, Alignment A>
void SetCase<Routine, Bytes, A>::setup(std::size_t /*n*/) {
	load_destination<A>(Bytes);
}

template <SetRoutine Routine, std::size_t Bytes, Alignment A>
void SetCase<Routine, Bytes, A>::block(std::size_t n) {
	for (std::size_t i = 0; i < n; ++i) {
		Routine(opaque(g_dest.data() + dest_offset(A)), opaque(0x5A), opaque(Bytes));
	}
}

template <CompareRoutine Routine, std::size_t Bytes>
void CompareCase<Routine, Bytes>::setup(std::size_t /*n*/) {
	for (std::size_t i = 0; i < Bytes; ++i) {
		const auto c = static_cast<uint8_t>('a' + (i % 26));
		g_source[16 + i] = c;
		g_dest[16 + i] = c;
	}
	g_source[16 + Bytes] = 0;
	g_dest[16 + Bytes] = 0;
}

template <CompareRoutine Routine, std::size_t Bytes>
void CompareCase<Routine, Bytes>::block(std::size_t n) {
	const auto* const a = reinterpret_cast<const char*>(g_source.data() + 16);
	const auto* const b = reinterpret_cast<const char*>(g_dest.data() + 16);
	for (std::size_t i = 0; i < n; ++i) {
		static_cast<void>(opaque(Routine(opaque(a), opaque(b))));
	}
}

// The library's routines through their std:: names, and the candidates: every instantiation the memory list makes.
#define DELUGE_MEMORY_SIZES(X, ...)                                                                                    \
	X(__VA_ARGS__, 16) X(__VA_ARGS__, 64) X(__VA_ARGS__, 256) X(__VA_ARGS__, 1024) X(__VA_ARGS__, 4096)
#define DELUGE_COPY_CASES(routine, bytes)                                                                              \
	template class CopyCase<routine, bytes, Alignment::ALIGNED>;                                                       \
	template class CopyCase<routine, bytes, Alignment::MISALIGNED>;
#define DELUGE_SET_CASES(routine, bytes)                                                                               \
	template class SetCase<routine, bytes, Alignment::ALIGNED>;                                                        \
	template class SetCase<routine, bytes, Alignment::MISALIGNED>;
#define DELUGE_OVERLAP_CASES(routine, bytes) template class OverlapCase<routine, bytes>;

DELUGE_MEMORY_SIZES(DELUGE_COPY_CASES, std::memcpy)
DELUGE_MEMORY_SIZES(DELUGE_SET_CASES, std::memset)
DELUGE_MEMORY_SIZES(DELUGE_OVERLAP_CASES, std::memmove)
template class CompareCase<std::strcmp, 8>;
template class CompareCase<std::strcmp, 64>;
template class CompareCase<std::strcmp, 256>;
template class CopyCase<std::memcpy, 4096, Alignment::RESIDENT>;
template class SetCase<std::memset, 4096, Alignment::RESIDENT>;

#ifdef DELUGE_BENCH_MEMORY_CANDIDATES
DELUGE_MEMORY_SIZES(DELUGE_COPY_CASES, bench_old_memcpy)
DELUGE_MEMORY_SIZES(DELUGE_SET_CASES, bench_old_memset)
DELUGE_MEMORY_SIZES(DELUGE_OVERLAP_CASES, bench_old_memmove)
DELUGE_MEMORY_SIZES(DELUGE_COPY_CASES, bench_newlib_memcpy)
DELUGE_MEMORY_SIZES(DELUGE_SET_CASES, bench_newlib_memset)
template class CompareCase<bench_old_strcmp, 8>;
template class CompareCase<bench_old_strcmp, 64>;
template class CompareCase<bench_old_strcmp, 256>;
template class CopyCase<bench_old_memcpy, 4096, Alignment::RESIDENT>;
template class SetCase<bench_old_memset, 4096, Alignment::RESIDENT>;
#endif

#undef DELUGE_OVERLAP_CASES
#undef DELUGE_SET_CASES
#undef DELUGE_COPY_CASES
#undef DELUGE_MEMORY_SIZES

} // namespace deluge::bench
