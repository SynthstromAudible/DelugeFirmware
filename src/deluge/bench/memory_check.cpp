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

#include "bench/memory_check.h"

#include "bench/memory_cases.h"
#include "bench/opaque.h"
#include "bench/runner.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>

namespace deluge::bench {

namespace {

/// The longest call checked.
constexpr std::size_t kLongest = 4097;
/// The bytes either side of a destination that must not change.
constexpr std::size_t kGuard = 16;
/// The highest alignment offset checked.
constexpr std::size_t kOffsets = 16;
/// The furthest memmove's destination is placed from its source, either way.
constexpr std::ptrdiff_t kFurthestShift = 64;
/// Room before a range's start, for a guard or memmove's shift back, and the same after its end.
constexpr std::size_t kRoom = kFurthestShift + kGuard;
constexpr std::size_t kBufferBytes = kRoom + kOffsets + kLongest + kRoom;

/// Every length from 0 to 64, then one below, at and above each power of two from 128 to 4096: the lengths where a
/// routine moves from one loop to the next.
constexpr std::array kLengths = [] {
	std::array<std::size_t, 65 + (3 * 6)> out{};
	std::size_t i = 0;
	for (std::size_t n = 0; n <= 64; ++n) {
		out[i++] = n;
	}
	for (std::size_t p = 128; p <= 4096; p *= 2) {
		out[i++] = p - 1;
		out[i++] = p;
		out[i++] = p + 1;
	}
	return out;
}();
static_assert(kLengths.back() == kLongest);

/// memmove's destination minus its source: overlapping by one byte, a word, a NEON register and more, both ways.
constexpr std::array<std::ptrdiff_t, 19> kShifts{
    -kFurthestShift, -17, -16, -9, -8, -4, -3, -2, -1, 0, 1, 2, 3, 4, 8, 9, 16, 17, kFurthestShift,
};

alignas(64) std::array<uint8_t, kBufferBytes> g_a{};
alignas(64) std::array<uint8_t, kBufferBytes> g_b{};

/// What a guard byte holds: a value no pattern below writes at the same place by chance more often than 1 in 256.
constexpr uint8_t kGuardByte = 0xEE;

/// @brief The byte at @p i of a memory pattern: every value 0–255, repeating every 256 bytes, so a byte copied from the
/// wrong place shows.
constexpr uint8_t pattern(std::size_t i) {
	return static_cast<uint8_t>((i * 167U) + 13U);
}

/// @brief The byte at @p i of a text: never 0 and never kTarget's high bit, so a string ends only where it is ended,
/// and a search finds only what is put there.
constexpr uint8_t text_byte(std::size_t i) {
	return static_cast<uint8_t>(1U + (((i * 37U) + 5U) % 0x7EU));
}

/// The byte check_find searches for: its high bit is set, so a routine that compares it as a signed char misses it.
constexpr uint8_t kTarget = 0xC3;

/// @brief Writes @p bytes of @p value at @p at a byte at a time through a volatile pointer, so the compiler does not
/// turn the loop into a call to the routine being checked.
void fill(uint8_t* at, std::size_t bytes, uint8_t value) {
	volatile uint8_t* const out = at;
	for (std::size_t i = 0; i < bytes; ++i) {
		out[i] = value;
	}
}

/// @brief Writes pattern(i) at each index i of [first, last) of @p buffer, as fill() does.
void fill_pattern(std::array<uint8_t, kBufferBytes>& buffer, std::size_t first, std::size_t last) {
	volatile uint8_t* const out = buffer.data();
	for (std::size_t i = first; i < last; ++i) {
		out[i] = pattern(i);
	}
}

/// @brief Writes a text of @p length bytes at @p at, its terminator, and non-zero bytes after it up to @p room.
void write_text(uint8_t* at, std::size_t length, std::size_t room) {
	volatile uint8_t* const out = at;
	for (std::size_t i = 0; i < room; ++i) {
		out[i] = i == length ? 0 : text_byte(i);
	}
}

/// @brief Whether the @p bytes at @p at all hold @p value.
bool all(const uint8_t* at, std::size_t bytes, uint8_t value) {
	for (std::size_t i = 0; i < bytes; ++i) {
		if (at[i] != value) {
			return false;
		}
	}
	return true;
}

constexpr int sign(int v) {
	return static_cast<int>(v > 0) - static_cast<int>(v < 0);
}

/// @brief The places a comparison is made to first differ at, in a range of @p length: the first, the second, the
/// middle and the last byte; fewer for a range under four bytes long.
std::array<std::size_t, 4> difference_places(std::size_t length) {
	const std::size_t second = std::min<std::size_t>(1, length);
	return {0, second, length / 2, length == 0 ? 0 : length - 1};
}

} // namespace

uint32_t check_copy(CopyRoutine copy) {
	uint32_t failures = 0;
	fill_pattern(g_a, 0, kBufferBytes);
	for (std::size_t src = 0; src < kOffsets; ++src) {
		for (std::size_t dst = 0; dst < kOffsets; ++dst) {
			for (const std::size_t n : kLengths) {
				uint8_t* const to = g_b.data() + kRoom + dst;
				fill(to - kGuard, kGuard + n + kGuard, kGuardByte);
				const std::size_t from = kRoom + src;
				void* const result = copy(opaque(to), opaque(g_a.data() + from), opaque(n));
				bool ok = result == to && all(to - kGuard, kGuard, kGuardByte) && all(to + n, kGuard, kGuardByte);
				for (std::size_t i = 0; ok && i < n; ++i) {
					ok = to[i] == pattern(from + i);
				}
				failures += ok ? 0 : 1;
			}
		}
	}
	return failures;
}

uint32_t check_move(CopyRoutine move) {
	uint32_t failures = 0;
	for (std::size_t src = 0; src < kOffsets; ++src) {
		for (const std::ptrdiff_t shift : kShifts) {
			for (const std::size_t n : kLengths) {
				const std::size_t from = kRoom + src;
				const auto to = static_cast<std::size_t>(static_cast<std::ptrdiff_t>(from) + shift);
				const std::size_t first = std::min(from, to) - kGuard;
				const std::size_t last = std::max(from, to) + n + kGuard;
				fill_pattern(g_a, first, last);
				uint8_t* const base = g_a.data();
				void* const result = move(opaque(base + to), opaque(base + from), opaque(n));
				bool ok = result == base + to;
				// Inside the destination, the source's bytes as they were; outside it, every byte as it was.
				for (std::size_t i = first; ok && i < last; ++i) {
					const bool inside = i >= to && i < to + n;
					ok = base[i] == (inside ? pattern(from + (i - to)) : pattern(i));
				}
				failures += ok ? 0 : 1;
			}
		}
	}
	return failures;
}

uint32_t check_set(SetRoutine set) {
	uint32_t failures = 0;
	for (const int value : {0x00, 0xA5, 0x17F}) {
		const auto byte = static_cast<uint8_t>(value);
		for (std::size_t dst = 0; dst < kOffsets; ++dst) {
			for (const std::size_t n : kLengths) {
				uint8_t* const to = g_b.data() + kRoom + dst;
				fill(to - kGuard, kGuard + n + kGuard, kGuardByte);
				void* const result = set(opaque(to), opaque(value), opaque(n));
				const bool ok = result == to && all(to - kGuard, kGuard, kGuardByte) && all(to, n, byte)
				                && all(to + n, kGuard, kGuardByte);
				failures += ok ? 0 : 1;
			}
		}
	}
	return failures;
}

namespace {

/// @brief check_bytes_compare() at one pair of starts and one length: equal, then differing at each place.
uint32_t compare_bytes(BytesCompareRoutine compare, uint8_t* a, uint8_t* b, std::size_t n) {
	for (std::size_t i = 0; i < n; ++i) {
		a[i] = pattern(i);
		b[i] = pattern(i);
	}
	// Bytes past the ranges that differ, so a routine that reads too far gives a wrong answer.
	a[n] = 0x00;
	b[n] = 0xFF;
	uint32_t failures = sign(compare(opaque(a), opaque(b), opaque(n))) == 0 ? 0 : 1;
	for (const std::size_t k : difference_places(n)) {
		if (k >= n) {
			continue;
		}
		// Differing in the high bit: read as signed, the order turns round.
		const uint8_t was = b[k];
		b[k] = static_cast<uint8_t>(was ^ 0x80U);
		const int expected = sign(static_cast<int>(a[k]) - static_cast<int>(b[k]));
		const bool ok = sign(compare(opaque(a), opaque(b), opaque(n))) == expected
		                && sign(compare(opaque(b), opaque(a), opaque(n))) == -expected;
		failures += ok ? 0 : 1;
		b[k] = was;
	}
	return failures;
}

/// @brief compare_texts() at one pair of starts and one length.
template <typename Check>
uint32_t compare_text_pair(Check check, uint8_t* a, uint8_t* b, std::size_t n) {
	write_text(a, n, n + kGuard);
	write_text(b, n, n + kGuard);
	const auto* const ta = reinterpret_cast<const char*>(a);
	const auto* const tb = reinterpret_cast<const char*>(b);
	uint32_t failures = check(ta, tb, n, 0) ? 0 : 1;
	for (const std::size_t k : difference_places(n)) {
		if (k >= n) {
			continue;
		}
		const uint8_t was = b[k];
		b[k] = static_cast<uint8_t>(was | 0x80U); // b is greater, unless read as signed
		failures += check(ta, tb, k, -1) && check(tb, ta, k, 1) ? 0 : 1;
		b[k] = 0; // b ends at k: a prefix of a
		failures += check(ta, tb, k, 1) && check(tb, ta, k, -1) ? 0 : 1;
		b[k] = was;
	}
	return failures;
}

} // namespace

uint32_t check_bytes_compare(BytesCompareRoutine compare) {
	uint32_t failures = 0;
	for (std::size_t ia = 0; ia < kOffsets; ia += 3) {
		for (std::size_t ib = 0; ib < kOffsets; ib += 5) {
			for (const std::size_t n : kLengths) {
				failures += compare_bytes(compare, g_a.data() + kRoom + ia, g_b.data() + kRoom + ib, n);
			}
		}
	}
	return failures;
}

namespace {

/// @brief The strcmp and strncmp checks: texts of every length at offsets of a and b, equal, then differing at each of
/// difference_places() in the high bit or by ending early. @p check is given the two texts, the place they differ at
/// (the length if they do not) and the sign they must compare with, and returns whether the routine agreed.
template <typename Check>
uint32_t compare_texts(Check check) {
	uint32_t failures = 0;
	for (std::size_t ia = 0; ia < kOffsets; ia += 3) {
		for (std::size_t ib = 0; ib < kOffsets; ib += 5) {
			for (const std::size_t n : kLengths) {
				// The texts' terminators and the bytes after them must fit before the room's end.
				if (n != kLongest) {
					failures += compare_text_pair(check, g_a.data() + kRoom + ia, g_b.data() + kRoom + ib, n);
				}
			}
		}
	}
	return failures;
}

} // namespace

uint32_t check_compare(CompareRoutine compare) {
	return compare_texts([compare](const char* a, const char* b, std::size_t /*differ*/, int expected) {
		return sign(compare(opaque(a), opaque(b))) == expected;
	});
}

uint32_t check_bounded_compare(BoundedCompareRoutine compare) {
	return compare_texts([compare](const char* a, const char* b, std::size_t differ, int expected) {
		// Bounded before the difference the texts are equal; at or past it, they compare as unbounded.
		return sign(compare(opaque(a), opaque(b), opaque(differ))) == 0
		       && sign(compare(opaque(a), opaque(b), opaque(differ + 1))) == expected
		       && sign(compare(opaque(a), opaque(b), opaque(kLongest + kRoom))) == expected;
	});
}

uint32_t check_length(LengthRoutine length) {
	uint32_t failures = 0;
	for (std::size_t at = 0; at < kOffsets; ++at) {
		for (const std::size_t n : kLengths) {
			if (n == kLongest) {
				continue;
			}
			uint8_t* const text = g_a.data() + kRoom + at;
			write_text(text, n, n + kGuard);
			failures += length(opaque(reinterpret_cast<const char*>(text))) == n ? 0 : 1;
		}
	}
	return failures;
}

uint32_t check_find(FindRoutine find) {
	uint32_t failures = 0;
	for (std::size_t at = 0; at < kOffsets; ++at) {
		for (const std::size_t n : kLengths) {
			if (n == kLongest) {
				continue;
			}
			uint8_t* const bytes = g_a.data() + kRoom + at;
			const auto* const text = reinterpret_cast<const char*>(bytes);
			write_text(bytes, n, n + kGuard);
			// Absent before the terminator, though present after it; the terminator itself is found.
			bytes[n + 1] = kTarget;
			bool ok = find(opaque(text), opaque(int{kTarget})) == nullptr && find(opaque(text), opaque(0)) == text + n;
			for (const std::size_t k : difference_places(n)) {
				if (k >= n) {
					continue;
				}
				const uint8_t was = bytes[k];
				bytes[k] = kTarget;
				// strchr takes an int and compares it converted to char: the same byte as kTarget passed negative.
				ok = ok && find(opaque(text), opaque(int{kTarget})) == text + k
				     && find(opaque(text), opaque(static_cast<int>(static_cast<int8_t>(kTarget)))) == text + k;
				bytes[k] = was;
			}
			failures += ok ? 0 : 1;
		}
	}
	return failures;
}

// The run-time ABI's entries clang and rustc call for copies, moves and fills (src/platform/mem). Each takes its own
// argument order and returns nothing; the 4- and 8-byte forms share these entries (the image's staging checks).
// NOLINTBEGIN(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)
extern "C" {
void __aeabi_memcpy(void* dst, const void* src, std::size_t bytes);
void __aeabi_memmove(void* dst, const void* src, std::size_t bytes);
void __aeabi_memset(void* dst, std::size_t bytes, int value);
void __aeabi_memclr(void* dst, std::size_t bytes);
}
// NOLINTEND(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)

namespace {

/// @brief __aeabi_memcpy as a CopyRoutine.
void* abi_copy(void* dst, const void* src, std::size_t bytes) {
	__aeabi_memcpy(dst, src, bytes);
	return dst;
}

/// @brief __aeabi_memmove as a CopyRoutine.
void* abi_move(void* dst, const void* src, std::size_t bytes) {
	__aeabi_memmove(dst, src, bytes);
	return dst;
}

/// @brief __aeabi_memset as a SetRoutine.
void* abi_set(void* dst, int value, std::size_t bytes) {
	__aeabi_memset(dst, bytes, value);
	return dst;
}

/// @brief __aeabi_memclr for the zero fills and __aeabi_memset for the rest, as a SetRoutine.
void* abi_clear(void* dst, int value, std::size_t bytes) {
	if ((value & 0xFF) == 0) {
		__aeabi_memclr(dst, bytes);
	}
	else {
		__aeabi_memset(dst, bytes, value);
	}
	return dst;
}

/// @brief The C library's strchr, as a FindRoutine: C++ declares it twice, for a const and a mutable text.
const char* find_in_library(const char* text, int c) {
	return std::strchr(text, c);
}

void print(void (*log)(std::string_view), std::string_view key, uint32_t failures) {
	std::array<char, kLineCapacity> buffer{};
	log(format_info_line(buffer, key, failures));
}

} // namespace

void memory_check(void (*log)(std::string_view line)) {
	print(log, "rtcheck_mem_memcpy_failures", check_copy(opaque(&std::memcpy)));
	print(log, "rtcheck_mem_memmove_failures", check_move(opaque(&std::memmove)));
	print(log, "rtcheck_mem_memset_failures", check_set(opaque(&std::memset)));
	print(log, "rtcheck_mem_aeabi_memcpy_failures", check_copy(opaque(&abi_copy)));
	print(log, "rtcheck_mem_aeabi_memmove_failures", check_move(opaque(&abi_move)));
	print(log, "rtcheck_mem_aeabi_memset_failures", check_set(opaque(&abi_set)));
	print(log, "rtcheck_mem_aeabi_memclr_failures", check_set(opaque(&abi_clear)));
	print(log, "rtcheck_mem_memcmp_failures", check_bytes_compare(opaque(&std::memcmp)));
	print(log, "rtcheck_mem_strcmp_failures", check_compare(opaque(&std::strcmp)));
	print(log, "rtcheck_mem_strncmp_failures", check_bounded_compare(opaque(&std::strncmp)));
	print(log, "rtcheck_mem_strlen_failures", check_length(opaque(&std::strlen)));
	print(log, "rtcheck_mem_strchr_failures", check_find(opaque(&find_in_library)));
}

} // namespace deluge::bench
