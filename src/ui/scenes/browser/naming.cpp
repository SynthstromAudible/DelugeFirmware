#include "ui/scenes/browser/naming.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace deluge::ui::scenes::browser {

namespace {

constexpr size_t kMaxSlotDigits = 3;
constexpr int32_t kMaxNumber = 9999;
constexpr char kDelimiter = ' ';

[[nodiscard]] constexpr char upper(char c) noexcept {
	return (c >= 'a' && c <= 'z') ? static_cast<char>(c - ('a' - 'A')) : c;
}

[[nodiscard]] constexpr bool is_digit(char c) noexcept {
	return c >= '0' && c <= '9';
}

[[nodiscard]] constexpr bool is_letter(char c) noexcept {
	return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

[[nodiscard]] constexpr bool starts_with_caseless(std::string_view name, std::string_view prefix) noexcept {
	return name.size() >= prefix.size()
	       && std::ranges::equal(name.substr(0, prefix.size()), prefix,
	                             [](char a, char b) { return upper(a) == upper(b); });
}

/// @brief A slot-form name split: the stem suffixes append to, and the letter it carries (0 for none).
struct SlotForm {
	std::string_view stem;
	char letter = 0;
};

/// @return @p name as `<slot_prefix><1-3 digits>[letter]`, or nothing when it is not one (always for an empty prefix).
[[nodiscard]] std::optional<SlotForm> slot_form(std::string_view name, std::string_view slot_prefix) noexcept {
	if (slot_prefix.empty() || name.size() <= slot_prefix.size() || !starts_with_caseless(name, slot_prefix)) {
		return std::nullopt;
	}
	size_t pos = slot_prefix.size();
	while (pos < name.size() && pos - slot_prefix.size() < kMaxSlotDigits && is_digit(name[pos])) {
		++pos;
	}
	if (pos == slot_prefix.size()) {
		return std::nullopt; // no digits: a name that happens to start with the prefix
	}
	if (pos == name.size()) {
		return SlotForm{.stem = name.substr(0, pos)};
	}
	if (pos + 1 == name.size() && is_letter(name[pos])) {
		return SlotForm{.stem = name.substr(0, pos), .letter = upper(name[pos])};
	}
	return std::nullopt;
}

/// @brief A numbered name split: the base before an existing numeric suffix, and the suffix's delimiter.
struct NumericForm {
	std::string_view base;
	char delimiter = kDelimiter;
};

[[nodiscard]] NumericForm numeric_form(std::string_view name) noexcept {
	for (const char candidate : {'_', ' '}) {
		const size_t at = name.rfind(candidate);
		if (at == std::string_view::npos || at + 1 >= name.size()) {
			continue;
		}
		if (std::ranges::all_of(name.substr(at + 1), is_digit)) {
			return NumericForm{.base = name.substr(0, at), .delimiter = candidate};
		}
	}
	return NumericForm{.base = name};
}

/// @return The number a `<prefix><digits>` family member carries, or 0 when @p name is not one. The digits must run to
///         the extension or the end: a dated neighbour ("JAM 12-01-05") is not in the "JAM " family.
///         Saturates at `kMaxNumber`.
[[nodiscard]] int32_t number_of_sibling(std::string_view name, std::string_view prefix) noexcept {
	if (!starts_with_caseless(name, prefix)) {
		return 0;
	}
	size_t pos = prefix.size();
	if (pos == name.size() || !is_digit(name[pos])) {
		return 0;
	}
	int32_t number = 0;
	for (; pos < name.size() && is_digit(name[pos]); ++pos) {
		number = std::min(number * 10 + (name[pos] - '0'), kMaxNumber);
	}
	return (pos == name.size() || name[pos] == '.') ? number : 0;
}

/// @return 0–25 when @p name is `<stem><letter>` with or without an extension, nothing otherwise.
[[nodiscard]] std::optional<int32_t> letter_variation(std::string_view name, std::string_view stem) noexcept {
	if (!starts_with_caseless(name, stem) || name.size() == stem.size()) {
		return std::nullopt;
	}
	const char letter = upper(name[stem.size()]);
	if (letter < 'A' || letter > 'Z') {
		return std::nullopt;
	}
	const size_t after = stem.size() + 1;
	if (after != name.size() && name[after] != '.') {
		return std::nullopt;
	}
	return letter - 'A';
}

/// @return @p number in decimal, at least @p min_digits wide with leading zeros.
[[nodiscard]] std::string decimal(int32_t number, size_t min_digits) {
	std::array<char, 12> buffer{};
	const auto end = std::to_chars(buffer.data(), buffer.data() + buffer.size(), number).ptr;
	const auto written = static_cast<size_t>(end - buffer.data());
	std::string out(min_digits > written ? min_digits - written : 0, '0');
	out.append(buffer.data(), written);
	return out;
}

} // namespace

NameFamily::NameFamily(std::string_view current, std::string_view slot_prefix) {
	if (const auto slot = slot_form(current, slot_prefix); slot.has_value()) {
		letter_stem_ = slot->stem;
	}
	else {
		const NumericForm numeric = numeric_form(current);
		number_prefix_.assign(numeric.base).push_back(numeric.delimiter);
	}
}

void NameFamily::observe(std::string_view file_name) noexcept {
	if (!letter_stem_.empty()) {
		if (const auto letter = letter_variation(file_name, letter_stem_); letter.has_value()) {
			taken_letters_ |= 1U << *letter;
		}
	}
	else {
		highest_number_ = std::max(highest_number_, number_of_sibling(file_name, number_prefix_));
	}
}

void NameFamily::restart() noexcept {
	highest_number_ = 0;
	taken_letters_ = 0;
}

std::optional<std::string> next_default_name(std::string_view current, std::string_view slot_prefix,
                                             const NameFamily& family) {
	if (const auto slot = slot_form(current, slot_prefix); slot.has_value()) {
		for (char c = (slot->letter == 0) ? 'A' : static_cast<char>(slot->letter + 1); c <= 'Z'; ++c) {
			if ((family.taken_letters() & (1U << (c - 'A'))) == 0) {
				std::string name{slot->stem};
				name.push_back(c);
				return name;
			}
		}
		return std::nullopt;
	}

	const NumericForm numeric = numeric_form(current);
	std::string prefix{numeric.base};
	prefix.push_back(numeric.delimiter);
	const int32_t highest = std::max(family.highest_number(), number_of_sibling(current, prefix));
	if (highest >= kMaxNumber) {
		return std::nullopt;
	}
	// An unnumbered original ("MYTRACK" alone) counts as 1, so its first variation is "MYTRACK 2".
	return prefix + decimal(std::max(highest, 1) + 1, 1);
}

bool caseless_equal(std::string_view a, std::string_view b) noexcept {
	return a.size() == b.size() && std::ranges::equal(a, b, [](char x, char y) { return upper(x) == upper(y); });
}

std::string_view stem_of(std::string_view name) noexcept {
	const size_t dot = name.rfind('.');
	return dot == std::string_view::npos ? name : name.substr(0, dot);
}

std::string next_slot_name(std::string_view last, std::string_view thing) {
	if (last.empty()) {
		return std::string{thing} + "1";
	}
	int32_t number = 0;
	size_t digits = 0;
	for (size_t i = thing.size(); i < last.size() && is_digit(last[i]); ++i) {
		number = number * 10 + (last[i] - '0');
		++digits;
	}
	return std::string{thing} + decimal(number + 1, digits);
}

} // namespace deluge::ui::scenes::browser
