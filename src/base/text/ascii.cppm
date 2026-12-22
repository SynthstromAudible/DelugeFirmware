/// @file
/// @brief ASCII text: case folding, caseless equality and prefixes, and digit runs, for the names a user types and the
/// card holds.
///        Bytes outside A to Z fold to themselves, as the C locale's tolower does.

export module deluge.base.text.ascii;

import std;

export namespace deluge::base::text {

/// @return @p c as lower case when it is 'A' to 'Z', else @p c.
[[nodiscard]] constexpr char to_lower(char c) {
	return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

/// @return Whether @p c is '0' to '9'.
[[nodiscard]] constexpr bool is_digit(char c) {
	return c >= '0' && c <= '9';
}

/// @return Whether @p a and @p b are the same length and differ at most in the case of A to Z.
[[nodiscard]] constexpr bool caseless_equal(std::string_view a, std::string_view b) {
	return std::ranges::equal(a, b, std::ranges::equal_to{}, to_lower, to_lower);
}

/// @return Whether @p text begins with @p prefix, the case of A to Z aside: true for the empty prefix.
[[nodiscard]] constexpr bool caseless_starts_with(std::string_view text, std::string_view prefix) {
	return text.size() >= prefix.size() && caseless_equal(text.substr(0, prefix.size()), prefix);
}

/// @return Whether every character of @p text is a digit: true for the empty text.
[[nodiscard]] constexpr bool all_digits(std::string_view text) {
	return std::ranges::all_of(text, is_digit);
}

} // namespace deluge::base::text
