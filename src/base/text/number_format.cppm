/// @file
/// @brief Numbers as text: integers, scaled and fixed decimals and slot names, written NUL-terminated into a caller's
///        buffer: integers without a divide, floats on `std::to_chars`. The one formatter for saves, names and the
///        screens.

export module deluge.base.text.number_format;

import std.compat;
import deluge.base.contract;

export namespace deluge::base::text {

/// @brief An integer type numbers are written from: any but `bool`, `char`, `wchar_t` and the `charN_t` types, which
///        are not numbers (and which `std::cmp_less` and `std::make_unsigned` refuse or mistreat). `signed char` and
///        `unsigned char` are allowed: they are `int8_t` and `uint8_t`.
template <typename I>
concept integer =
    std::integral<I> && !std::same_as<std::remove_cv_t<I>, bool> && !std::same_as<std::remove_cv_t<I>, char>
    && !std::same_as<std::remove_cv_t<I>, wchar_t> && !std::same_as<std::remove_cv_t<I>, char8_t>
    && !std::same_as<std::remove_cv_t<I>, char16_t> && !std::same_as<std::remove_cv_t<I>, char32_t>;

} // namespace deluge::base::text

/// The integer formatter, in a namespace of its own because the device image places `deluge::base::text` in SDRAM by
/// name (scripts/layers.toml) and the audio tier's recorders name their files with this one: it stays in SRAM.
/// `deluge::base::text` re-exports it, and callers name it there.
export namespace deluge::base::digits {

/// @brief The decimal digits of @p magnitude, most significant first, into @p out, with no divide: the A9 has no
///        divider, and code built for size keeps a divide by a constant as a call to the library's.
/// @return How many digits were written.
template <std::unsigned_integral M>
constexpr std::size_t decimal_digits(std::span<char, std::numeric_limits<M>::digits10 + 1> out, M magnitude) {
	std::size_t count = 0;
	if constexpr (std::numeric_limits<M>::digits <= 32) {
		auto rest = static_cast<uint32_t>(magnitude);
		do {
			// rest / 10, exactly for every uint32_t: 0xCCCCCCCD is 2^35 / 10 rounded up.
			const auto tenth = static_cast<uint32_t>((uint64_t{rest} * 0xCCCC'CCCDU) >> 35U);
			out[count++] = static_cast<char>('0' + (rest - (tenth * 10U)));
			rest = tenth;
		} while (rest != 0);
		std::ranges::reverse(out.first(count));
	}
	else {
		// Each digit by subtracting its power of ten: no divide and no 64-bit multiply.
		constexpr std::size_t kPowers = std::numeric_limits<M>::digits10 + 1;
		M power = 1;
		std::array<M, kPowers> powers{};
		for (M& p : powers) {
			p = power;
			power = static_cast<M>(power * 10U);
		}
		for (std::size_t i = kPowers; i-- > 0;) {
			char digit = '0';
			while (magnitude >= powers[i]) {
				magnitude = static_cast<M>(magnitude - powers[i]);
				++digit;
			}
			if (count > 0 || digit != '0' || i == 0) {
				out[count++] = digit;
			}
		}
	}
	return count;
}

/// @brief @p value in decimal, its digits zero-padded to at least @p min_digits (a leading `-` is not counted),
///        written into @p out with a terminator.
/// @pre @p out holds the text and its terminator: 12 bytes hold any `int32_t` unpadded, 21 any `uint64_t`.
/// @return The text, without the terminator.
template <text::integer I>
[[nodiscard]] constexpr std::string_view format_int(std::span<char> out, I value, int32_t min_digits = 1) {
	using Magnitude = std::make_unsigned_t<I>;
	const bool negative = std::cmp_less(value, 0);
	const auto magnitude =
	    negative ? static_cast<Magnitude>(Magnitude{0} - static_cast<Magnitude>(value)) : static_cast<Magnitude>(value);
	std::array<char, std::numeric_limits<Magnitude>::digits10 + 1> magnitude_text{};
	const std::size_t count = decimal_digits(magnitude_text, magnitude);
	const std::size_t padding = std::cmp_greater(min_digits, count) ? static_cast<std::size_t>(min_digits) - count : 0;
	const std::size_t length = (negative ? 1U : 0U) + padding + count;
	contract::expects(length < out.size());
	auto cursor = out.begin();
	if (negative) {
		*cursor++ = '-';
	}
	cursor = std::ranges::fill_n(cursor, static_cast<std::ptrdiff_t>(padding), '0');
	cursor =
	    std::ranges::copy(magnitude_text.begin(), magnitude_text.begin() + static_cast<std::ptrdiff_t>(count), cursor)
	        .out;
	*cursor = '\0';
	return {out.data(), length};
}

} // namespace deluge::base::digits

export namespace deluge::base::text {

using digits::format_int;

/// @brief @p value rounded to @p max_decimals decimals (exactly, halves to even), with trailing zeros trimmed down to
///        @p min_decimals and the point dropped when none remain; written into @p out with a terminator. A value that
///        rounds to zero has no sign. Infinity and not-a-number are written as `inf`, `-inf` and `nan`.
/// @pre 0 <= @p min_decimals <= @p max_decimals <= 16, and @p out holds the text and its terminator.
/// @return The text, without the terminator.
[[nodiscard]] std::string_view format_fixed(std::span<char> out, float value, int32_t min_decimals,
                                            int32_t max_decimals);

/// @brief A slot's name: @p slot as @ref format_int writes it, then the letter of @p sub_slot ('A' for 0) when it is
///        0 to 25. Any other sub-slot (-1 for none, or a hand-edited song's) names the slot alone.
/// @pre @p out holds the text and its terminator.
/// @return The text, without the terminator.
[[nodiscard]] std::string_view format_slot(std::span<char> out, int32_t slot, int32_t sub_slot, int32_t min_digits = 1);

/// @brief @p value in decimal as a `std::string`, its digits zero-padded to at least @p min_digits: for text built by
///        concatenation, where `std::format` would do and the device image cannot afford it (its argument scanner
///        links float formatting and the locale).
///
/// It allocates, and it runs from SDRAM: code on the audio tier writes the digits into a buffer with @ref format_int
/// instead.
/// @pre @p min_digits <= 20.
template <integer I>
[[nodiscard]] std::string int_text(I value, int32_t min_digits = 1) {
	contract::expects(min_digits <= 20);
	std::array<char, 1 + 20 + std::numeric_limits<std::make_unsigned_t<I>>::digits10 + 2> out{};
	return std::string{format_int(out, value, min_digits)};
}

/// @brief @p value in units of 10^-@p places, as a decimal: the digits zero-padded to at least @p places + 1 so a
///        whole digit always precedes the point (5 at 2 places is "0.05"), the sign outside the padding ("-0.05"),
///        written into @p out with a terminator. At no places it is @ref format_int.
/// @pre 0 <= @p places <= 10, and @p out holds the text and its terminator: 24 bytes hold any `int32_t`.
/// @return The text, without the terminator.
[[nodiscard]] constexpr std::string_view format_decimal(std::span<char> out, int32_t value, int32_t places) {
	contract::expects(places >= 0 && places <= 10);
	if (places == 0) {
		return format_int(out, value);
	}
	std::array<char, 24> digits{};
	const std::string_view padded = format_int(digits, value, places + 1);
	const std::size_t point = padded.size() - static_cast<std::size_t>(places);
	contract::expects(padded.size() + 1 < out.size());
	auto cursor = std::ranges::copy(padded.substr(0, point), out.begin()).out;
	*cursor++ = '.';
	cursor = std::ranges::copy(padded.substr(point), cursor).out;
	*cursor = '\0';
	return {out.data(), padded.size() + 1};
}

} // namespace deluge::base::text
