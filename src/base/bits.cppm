/// @file
/// @brief Bit and shift helpers the leaf libraries share.

export module deluge.base.bits;
import std.compat;

export namespace deluge::base {

/// @brief The value with only bit @p n set.
template <std::size_t n, typename T = int32_t>
inline constexpr T bit_v = T{1} << n;

/// @brief The top bit of a @p width-bit field.
template <std::size_t width, typename T = int32_t>
inline constexpr T bit_value_v = bit_v<width - 1, T>;

/// @brief The low @p width bits set.
template <std::size_t width, typename T = int32_t>
inline constexpr T bitmask_v = bit_v<width, T> - 1;

/// @brief One above the midpoint of @p T's range: 0x80000000 for uint32_t, 0 for int32_t.
template <typename T>
inline constexpr T median_value_v = (std::numeric_limits<T>::max() / 2) + (std::numeric_limits<T>::min() / 2) + 1;

/// @brief @p value shifted right by @p rshift, rounded to nearest (halves up).
/// @param value The value to shift.
/// @param rshift The shift, 1 to 31.
/// @return The rounded quotient.
constexpr uint32_t rshift_round(uint32_t value, uint32_t rshift) {
	return (value + (1 << (rshift - 1))) >> rshift;
}

/// @brief @p number shifted left by @p magnitude, or right by its negation when negative.
/// @param number Value to shift.
/// @param magnitude Signed shift; positive shifts left.
/// @return The shifted value.
constexpr int32_t increase_magnitude(int32_t number, int32_t magnitude) {
	if (magnitude >= 0) {
		return number << magnitude;
	}
	return number >> (-magnitude);
}

} // namespace deluge::base
