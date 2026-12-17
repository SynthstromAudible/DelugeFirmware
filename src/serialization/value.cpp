#include "serialization/value.h"

#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

namespace deluge::serialization {

namespace {

/// @brief The shortest text that reads back as @p n, at its own width, as a number; `null` when it is not finite.
template <typename Real>
Value real_of(Real n) {
	if (!std::isfinite(n)) {
		return Value::make_null();
	}
	std::array<char, 32> digits{};
	const auto [end, error] = std::to_chars(digits.data(), digits.data() + digits.size(), n);
	return Value::make_number_text(std::string{digits.data(), end});
}

/// @brief @p text read whole as a @p T.
/// @return The number, or nullopt unless all of @p text is one in range.
template <typename T>
std::optional<T> read_whole(std::string_view text) {
	T value{};
	const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
	if (error != std::errc{} || end != text.data() + text.size()) {
		return std::nullopt;
	}
	return value;
}

} // namespace

Value Value::make_real(double n) {
	return real_of(n);
}

Value Value::make_real(float n) {
	return real_of(n);
}

std::optional<int64_t> Value::as_integer() const {
	if (!is_number() || str().find_first_of(".eE") != std::string::npos) {
		return std::nullopt;
	}
	return read_whole<int64_t>(str());
}

std::optional<double> Value::as_real() const {
	if (!is_number()) {
		return std::nullopt;
	}
	return read_whole<double>(str());
}

std::optional<bool> Value::as_bool() const {
	if (!is_bool()) {
		return std::nullopt;
	}
	return str() == "true";
}

} // namespace deluge::serialization
