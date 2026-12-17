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

#include "bench/runtime_check.h"

#include "bench/memory_check.h"
#include "bench/opaque.h"
#include "bench/runner.h"

#include <array>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <memory>
#include <numbers>
#include <string_view>
#include <system_error>

namespace deluge::bench {

namespace {

/// @brief A 32-bit FNV-1a hash, fed bytes and words.
class Fnv {
public:
	void byte(uint8_t b) {
		hash_ ^= b;
		hash_ *= 16777619U;
	}
	void bytes(std::string_view text) {
		for (const char c : text) {
			byte(static_cast<uint8_t>(c));
		}
	}
	void word(uint64_t w) {
		for (int i = 0; i < 8; ++i) {
			byte(static_cast<uint8_t>(w >> (8 * i)));
		}
	}
	[[nodiscard]] uint32_t value() const { return hash_; }

private:
	uint32_t hash_ = 2166136261U;
};

constexpr double kInf = std::numeric_limits<double>::infinity();
constexpr double kNan = std::numeric_limits<double>::quiet_NaN();
constexpr float kInfF = std::numeric_limits<float>::infinity();
constexpr float kNanF = std::numeric_limits<float>::quiet_NaN();

constexpr std::array kRoundDoubles{
    0.0,
    -0.0,
    0.5,
    -0.5,
    1.5,
    -1.5,
    2.5,
    -2.5,
    0x1p52 - 0.5,
    -0x1p52 + 0.5,
    0x1p52,
    -0x1p52,
    0x1p62,
    -0x1p62,
    1e9 + 0.5,
    -1e9 - 0.5,
    0.49999999999999994,
    2147483647.5,
    -2147483648.5,
    1e-300,
    123456.789,
    -123456.789,
    0x1p31 - 0.5,
    0x1p31 + 0.5,
};
constexpr std::array kRoundDoublesOut{kNan, kInf, -kInf, 0x1p63, -0x1p63 - 0x1p11, 1e19, -1e19, 1e300};

constexpr std::array kRoundFloats{
    0.0F,           -0.0F,           0.5F,      -0.5F,    1.5F,     -1.5F,     2.5F,        -2.5F,
    0x1p23F - 0.5F, -0x1p23F + 0.5F, 0x1p23F,   -0x1p23F, 0x1p30F,  -0x1p30F,  0.49999997F, -0.49999997F,
    -0x1p31F,       123.456F,        -123.456F, 1e-30F,   65535.5F, -65535.5F, 0x1p24F,     -0x1p24F,
};
constexpr std::array kRoundFloatsOut{kNanF, kInfF, -kInfF, 0x1p31F, 3e9F, -3e9F, 1e20F, -1e30F};

/// NUL-terminated, for the C library's readers.
constexpr std::array<const char*, 16> kIntegerTexts{
    "0",          "-0",          "42",    "-42",  "  17", "+9", "2147483647",          "-2147483648",
    "2147483648", "-2147483649", "12abc", "0x1F", "077",  "",   "9223372036854775807", "-9223372036854775809",
};

constexpr std::array kFloats{
    0.0F,          -0.0F,
    1.0F,          0.1F,
    1.0F / 3.0F,   1e-7F,
    3.4028235e38F, 1.17549435e-38F,
    1.4e-45F,      std::numbers::pi_v<float>,
    -2.5e-12F,     65504.0F,
    0.3F,          123456.79F,
    1e10F,         -7.0e-39F,
};
constexpr std::array kDoubles{
    0.0,
    -0.0,
    1.0,
    0.1,
    1.0 / 3.0,
    1e-7,
    1.7976931348623157e308,
    2.2250738585072014e-308,
    5e-324,
    std::numbers::pi,
    -2.5e-120,
    1e23,
    0.3,
    123456.789012345,
    9007199254740993.0,
    -7.0e-310,
};

/// Texts std::from_chars reads besides the shortest forms: rounding halfway, out of range, a subnormal, partial input.
constexpr std::array<std::string_view, 12> kRealTexts{
    "1e400",
    "-1e400",
    "1e-400",
    "3.4028236e38",
    "1e-46",
    "0.1e1",
    "1.5000000000000000000000001",
    "2.5e",
    "nan",
    "-inf",
    "1.0000000596046447753906250",
    "123abc",
};

/// @brief Hashes from_chars of @p text as a T: the bits read, the error, and how far it read. The value of a read
/// that fails is not hashed: the standard leaves it unmodified, but libc++ stores the infinity or zero the text rounds
/// to, and the firmware drops it either way.
template <typename T>
void read_real(Fnv& hash, std::string_view text) {
	const char* const first = std::to_address(text.begin());
	T value{};
	const auto [end, error] = std::from_chars(opaque(first), first + text.size(), value);
	if (error != std::errc{}) {
		hash.word(0);
	}
	else if constexpr (sizeof(T) == 8) {
		hash.word(std::bit_cast<uint64_t>(value));
	}
	else {
		hash.word(std::bit_cast<uint32_t>(value));
	}
	hash.word(static_cast<uint32_t>(error));
	hash.word(static_cast<uint64_t>(end - first));
}

/// @brief Hashes the shortest text of each of @p values, into @p text_hash, and the value read back from it, into
/// @p read_hash.
template <typename T, std::size_t N>
void round_trip(Fnv& text_hash, Fnv& read_hash, const std::array<T, N>& values) {
	for (const T v : values) {
		std::array<char, 48> text{};
		const auto [end, error] = std::to_chars(text.data(), text.data() + text.size(), opaque(v));
		const std::string_view written{text.data(), error == std::errc{} ? end : text.data()};
		text_hash.bytes(written);
		text_hash.byte(0);
		read_real<T>(read_hash, written);
	}
}

/// @brief xorshift64*: a fixed sequence of bit patterns, the same on every image.
class Bits {
public:
	[[nodiscard]] uint64_t next() {
		state_ ^= state_ >> 12;
		state_ ^= state_ << 25;
		state_ ^= state_ >> 27;
		return state_ * 0x2545F4914F6CDD1DULL;
	}

private:
	uint64_t state_ = 0x9E3779B97F4A7C15ULL;
};

/// Values per type in the sweeps: random bit patterns cover every exponent, subnormals, infinities and NaNs.
constexpr uint32_t kSweepCount = 1U << 19;

/// @brief What a sweep found: the hash of every text written and value read back, and how many values did not come
/// back as they went in.
struct Sweep {
	Fnv text;
	Fnv read;
	uint32_t failures = 0;
};

/// @brief Writes kSweepCount random T in the shortest form and reads each back. A NaN must come back as a NaN; its
/// payload is not part of the text, so it is not hashed, nor is its text, which the libraries spell differently
/// (libc++ writes a signaling NaN `nan(snan)`) and the firmware never writes (it saves a NaN as null). Every other
/// value must come back bit for bit.
template <typename T, typename Word>
[[nodiscard]] Sweep sweep_reals() {
	Sweep out;
	Bits bits;
	for (uint32_t i = 0; i < kSweepCount; ++i) {
		const T v = std::bit_cast<T>(static_cast<Word>(bits.next()));
		std::array<char, 48> text{};
		const auto [end, error] = std::to_chars(text.data(), text.data() + text.size(), opaque(v));
		if (error != std::errc{}) {
			++out.failures;
			continue;
		}
		const bool nan = std::isnan(v);
		out.text.bytes(nan ? std::string_view{"nan"} : std::string_view{text.data(), end});
		out.text.byte(0);
		T back{};
		const auto [read_end, read_error] = std::from_chars(opaque(text.data()), end, back);
		out.read.word(nan ? 0 : static_cast<uint64_t>(std::bit_cast<Word>(back)));
		const bool same = nan ? std::isnan(back) : std::bit_cast<Word>(back) == std::bit_cast<Word>(v);
		if (read_error != std::errc{} || read_end != end || !same) {
			++out.failures;
		}
	}
	return out;
}

/// @brief Writes kSweepCount random int64_t and int32_t in bases 10 and 16 and reads each back.
[[nodiscard]] Sweep sweep_integers() {
	Sweep out;
	Bits bits;
	for (uint32_t i = 0; i < kSweepCount; ++i) {
		const uint64_t word = bits.next();
		// A random shift spreads the values over every length, not just the 19- and 20-digit ones.
		const auto wide = static_cast<int64_t>(word) >> (word & 63U);
		const auto narrow = static_cast<int32_t>(wide);
		for (const int base : {10, 16}) {
			std::array<char, 72> text{};
			char* at = std::to_chars(text.data(), text.data() + text.size(), opaque(wide), base).ptr;
			*at++ = ' ';
			char* const end = std::to_chars(at, text.data() + text.size(), opaque(narrow), base).ptr;
			out.text.bytes({text.data(), end});
			out.text.byte(0);
			int64_t wide_back = 0;
			int32_t narrow_back = 0;
			const auto wide_read = std::from_chars(opaque(text.data()), at - 1, wide_back, base);
			const auto narrow_read = std::from_chars(opaque(at), end, narrow_back, base);
			out.read.word(static_cast<uint64_t>(wide_back));
			out.read.word(static_cast<uint32_t>(narrow_back));
			if (wide_read.ec != std::errc{} || wide_read.ptr != at - 1 || wide_back != wide
			    || narrow_read.ec != std::errc{} || narrow_read.ptr != end || narrow_back != narrow) {
				++out.failures;
			}
		}
	}
	return out;
}

void print(void (*log)(std::string_view), std::string_view key, uint32_t value) {
	std::array<char, kLineCapacity> buffer{};
	log(format_info_line(buffer, key, value));
}

void print(void (*log)(std::string_view), std::string_view key, const Fnv& hash) {
	print(log, key, hash.value());
}

/// @brief Prints a sweep as three lines: its two hashes, compared across images, and its failures, which must be 0 on
/// every image.
void print(void (*log)(std::string_view), std::string_view key, const Sweep& sweep) {
	std::array<char, 48> name{};
	const auto line = [&](std::string_view suffix) {
		const std::size_t n = key.copy(name.data(), name.size());
		const std::size_t m = suffix.copy(name.data() + n, name.size() - n);
		return std::string_view{name.data(), n + m};
	};
	print(log, line("_text"), sweep.text);
	print(log, line("_read"), sweep.read);
	print(log, line("_failures"), sweep.failures);
}

} // namespace

void runtime_check(void (*log)(std::string_view line)) {
	Fnv llround_in;
	Fnv lround_in;
	for (const double v : kRoundDoubles) {
		llround_in.word(static_cast<uint64_t>(std::llround(opaque(v))));
		lround_in.word(static_cast<uint64_t>(std::lround(opaque(v))));
	}
	Fnv llround_out;
	Fnv lround_out;
	for (const double v : kRoundDoublesOut) {
		llround_out.word(static_cast<uint64_t>(std::llround(opaque(v))));
		lround_out.word(static_cast<uint64_t>(std::lround(opaque(v))));
	}
	Fnv lroundf_in;
	for (const float v : kRoundFloats) {
		lroundf_in.word(static_cast<uint64_t>(std::lroundf(opaque(v))));
	}
	Fnv lroundf_out;
	for (const float v : kRoundFloatsOut) {
		lroundf_out.word(static_cast<uint64_t>(std::lroundf(opaque(v))));
	}

	Fnv strtol_hash;
	Fnv strtoll_hash;
	Fnv atoi_hash;
	for (const char* const text : kIntegerTexts) {
		char* end = nullptr;
		strtol_hash.word(static_cast<uint64_t>(std::strtol(opaque(text), &end, 0)));
		strtol_hash.word(static_cast<uint64_t>(end - text));
		strtoll_hash.word(static_cast<uint64_t>(std::strtoll(opaque(text), &end, 10)));
		strtoll_hash.word(static_cast<uint64_t>(end - text));
		// atoi's result past int is undefined, so only the texts in int's range are read with it.
		const long long whole = std::strtoll(text, nullptr, 10);
		if (whole >= std::numeric_limits<int>::min() && whole <= std::numeric_limits<int>::max()) {
			// NOLINTNEXTLINE(bugprone-unchecked-string-to-number-conversion): atoi itself is what is checked.
			atoi_hash.word(static_cast<uint64_t>(std::atoi(opaque(text))));
		}
	}

	Fnv to_chars_f32;
	Fnv from_chars_f32;
	round_trip(to_chars_f32, from_chars_f32, kFloats);
	Fnv to_chars_f64;
	Fnv from_chars_f64;
	round_trip(to_chars_f64, from_chars_f64, kDoubles);
	Fnv from_chars_edges;
	for (const std::string_view text : kRealTexts) {
		read_real<float>(from_chars_edges, text);
		read_real<double>(from_chars_edges, text);
	}

	print(log, "rtcheck_llround", llround_in);
	print(log, "rtcheck_llround_out_of_range", llround_out);
	print(log, "rtcheck_lround", lround_in);
	print(log, "rtcheck_lround_out_of_range", lround_out);
	print(log, "rtcheck_lroundf", lroundf_in);
	print(log, "rtcheck_lroundf_out_of_range", lroundf_out);
	print(log, "rtcheck_strtol", strtol_hash);
	print(log, "rtcheck_strtoll", strtoll_hash);
	print(log, "rtcheck_atoi", atoi_hash);
	print(log, "rtcheck_to_chars_f32", to_chars_f32);
	print(log, "rtcheck_from_chars_f32", from_chars_f32);
	print(log, "rtcheck_to_chars_f64", to_chars_f64);
	print(log, "rtcheck_from_chars_f64", from_chars_f64);
	print(log, "rtcheck_from_chars_edges", from_chars_edges);
	print(log, "rtcheck_sweep_f32", sweep_reals<float, uint32_t>());
	print(log, "rtcheck_sweep_f64", sweep_reals<double, uint64_t>());
	print(log, "rtcheck_sweep_int", sweep_integers());
	memory_check(log);
}

} // namespace deluge::bench
