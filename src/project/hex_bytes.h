#pragma once

/// @file
/// @brief Byte arrays as the song file's hex-bytes attributes hold them: two upper-case digits a byte.

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace deluge::project {

/// @brief @p bytes as a hex-bytes attribute.
[[nodiscard]] inline std::string hex_of(std::span<const int8_t> bytes) {
	constexpr std::string_view kDigits = "0123456789ABCDEF";
	std::string out;
	out.reserve(2 * bytes.size());
	for (const int8_t b : bytes) {
		const auto u = static_cast<uint8_t>(b);
		out.push_back(kDigits[u >> 4]);
		out.push_back(kDigits[u & 0xF]);
	}
	return out;
}

/// @brief Read a hex-bytes attribute (with or without `0x`) into @p bytes; bytes it lacks keep their value.
/// @return False when a digit is not hex (the bytes before it are read).
inline bool read_hex(std::string_view digits, std::span<int8_t> bytes) {
	if (digits.starts_with("0x") || digits.starts_with("0X")) {
		digits.remove_prefix(2);
	}
	const auto nibble = [](char c) -> int {
		if (c >= '0' && c <= '9') {
			return c - '0';
		}
		if (c >= 'A' && c <= 'F') {
			return c - 'A' + 10;
		}
		if (c >= 'a' && c <= 'f') {
			return c - 'a' + 10;
		}
		return -1;
	};
	for (std::size_t i = 0; i < bytes.size() && 2 * i + 1 < digits.size(); ++i) {
		const int high = nibble(digits[2 * i]);
		const int low = nibble(digits[2 * i + 1]);
		if (high < 0 || low < 0) {
			return false;
		}
		bytes[i] = static_cast<int8_t>(static_cast<uint8_t>(high << 4 | low));
	}
	return true;
}

} // namespace deluge::project
