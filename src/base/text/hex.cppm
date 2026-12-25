/// @file
/// @brief Hexadecimal: fixed-width fields, upper-case as the song and pattern files hold note data and automation or
///        lower-case as a USB id is written, and their parse.

export module deluge.base.text.hex;

import std.compat;
import deluge.base.contract;
import deluge.base.text.number_format;

export namespace deluge::base::text {

/// @brief An unsigned integer type a hexadecimal field holds: not `bool` and not a character type.
template <typename U>
concept unsigned_integer = integer<U> && std::unsigned_integral<U>;

/// @brief The letters a hexadecimal field is written in.
enum class HexCase : uint8_t {
	Upper, ///< "1C75", as the song and preset records hold their fields
	Lower, ///< "1c75", as lsusb shows a USB id
};

/// @brief The low @p digits nibbles of @p value in hexadecimal, most significant first, zero-padded, in @p letters,
///        written into @p out with a terminator. A field narrower than the value keeps its low nibbles, as a
///        fixed-width record holds them.
/// @pre 1 <= @p digits <= 2 * sizeof(U), and @p out holds @p digits characters and the terminator.
/// @return The text, without the terminator.
template <unsigned_integer U>
[[nodiscard]] constexpr std::string_view format_hex(std::span<char> out, U value,
                                                    int32_t digits = 2 * static_cast<int32_t>(sizeof(U)),
                                                    HexCase letters = HexCase::Upper) {
	contract::expects(digits >= 1 && digits <= 2 * static_cast<int32_t>(sizeof(U)));
	const auto count = static_cast<std::size_t>(digits);
	contract::expects(count < out.size());
	const std::string_view digit_chars = letters == HexCase::Upper ? "0123456789ABCDEF" : "0123456789abcdef";
	for (std::size_t i = count; i-- > 0;) {
		out[i] = digit_chars[static_cast<std::size_t>(value & 0xFU)];
		value = static_cast<U>(value >> 4U);
	}
	out[count] = '\0';
	return {out.data(), count};
}

/// @brief @p text read as one hexadecimal number, in either case.
/// @return The number; empty if @p text is empty, holds anything but hexadecimal digits (a sign or an `0x` included),
///         or is too large for `U`.
template <unsigned_integer U>
[[nodiscard]] constexpr std::optional<U> parse_hex(std::string_view text) {
	if (text.empty()) {
		return std::nullopt;
	}
	constexpr auto kTopNibbleShift = std::numeric_limits<U>::digits - 4;
	U value{};
	for (const char c : text) {
		uint32_t nibble = 0;
		if (c >= '0' && c <= '9') {
			nibble = static_cast<uint32_t>(c - '0');
		}
		else if ((c | 0x20) >= 'a' && (c | 0x20) <= 'f') {
			nibble = static_cast<uint32_t>((c | 0x20) - 'a' + 10);
		}
		else {
			return std::nullopt;
		}
		if ((value >> kTopNibbleShift) != 0) {
			return std::nullopt;
		}
		value = static_cast<U>((value << 4U) | nibble);
	}
	return value;
}

} // namespace deluge::base::text
