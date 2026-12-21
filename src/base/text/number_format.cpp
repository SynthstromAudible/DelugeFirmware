module deluge.base.text.number_format;

import std.compat;
import deluge.base.contract;

namespace deluge::base::text {

std::string_view format_fixed(std::span<char> out, float value, int32_t min_decimals, int32_t max_decimals) {
	contract::expects(0 <= min_decimals && min_decimals <= max_decimals && max_decimals <= 16);
	// The widest finite float in fixed notation: a sign, 39 integer digits, a point and 16 decimals.
	std::array<char, 64> text{};
	const auto [end, error] = std::to_chars(text.data(), text.data() + text.size(), static_cast<double>(value),
	                                        std::chars_format::fixed, max_decimals);
	contract::ensures(error != std::errc::value_too_large); // to_chars's only failure
	std::string_view shown{text.data(), end};
	if (const std::size_t point = shown.find('.'); point != std::string_view::npos) {
		const std::size_t fewest = point + 1 + static_cast<std::size_t>(min_decimals);
		std::size_t last = shown.size();
		while (last > fewest && shown[last - 1] == '0') {
			--last;
		}
		shown = shown.substr(0, last == point + 1 ? point : last);
	}
	if (shown.starts_with('-') && shown.find_first_not_of("0.", 1) == std::string_view::npos) {
		shown.remove_prefix(1); // a value that rounds to zero is zero
	}
	contract::expects(shown.size() < out.size());
	const auto cursor = std::ranges::copy(shown, out.begin()).out;
	*cursor = '\0';
	return {out.data(), shown.size()};
}

std::string_view format_slot(std::span<char> out, int32_t slot, int32_t sub_slot, int32_t min_digits) {
	const std::string_view number = format_int(out, slot, min_digits);
	if (sub_slot < 0 || sub_slot >= 26) {
		return number;
	}
	contract::expects(number.size() + 1 < out.size());
	out[number.size()] = static_cast<char>('A' + sub_slot);
	out[number.size() + 1] = '\0';
	return {out.data(), number.size() + 1};
}

} // namespace deluge::base::text
