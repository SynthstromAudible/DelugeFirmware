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

#pragma once

#include <algorithm>
#include <array>
#include <concepts>
#include <cstdint>
#include <format>
#include <optional>
#include <ostream>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "cppspec.hpp"

import deluge.base.log;

/// @file
/// @brief Matchers over captured log records: a spec asserts that a call logged what it should, by channel, level,
///        format text and fields, never by the rendered line's wording:
///        `to_contain_record(expect(logs.records()), expect_record<audio>(Level::Warn, "…"_f).with_field("count", 3))`.
namespace deluge::test::matchers {

/// @brief A record a spec expects: its channel, level and format text, and any fields it must carry.
struct ExpectedRecord {
	std::string channel;
	deluge::log::Level level;
	std::string format;
	std::vector<std::pair<std::string, deluge::log::Value>> fields;

	/// @brief Also require the argument named @p name to equal @p value. Integers compare by value across
	///        signedness, so `with_field("count", 3)` matches an unsigned field.
	ExpectedRecord with_field(std::string name, deluge::log::Value value) && {
		fields.emplace_back(std::move(name), std::move(value));
		return std::move(*this);
	}

	/// @brief `with_field` for any integer, so a spec writes `with_field("count", 3)`.
	template <std::integral I>
	requires(!std::same_as<I, bool>)
	ExpectedRecord with_field(std::string name, I value) && {
		if constexpr (std::is_signed_v<I>) {
			return std::move(*this).with_field(std::move(name), deluge::log::Value{static_cast<std::int64_t>(value)});
		}
		else {
			return std::move(*this).with_field(std::move(name), deluge::log::Value{static_cast<std::uint64_t>(value)});
		}
	}

	/// @brief The record, as a failure message names it.
	[[nodiscard]] std::string describe() const {
		return std::format("a {} record on {} with format \"{}\"", level_name(level), channel, format);
	}

	/// @brief A level's name.
	static std::string_view level_name(deluge::log::Level level) {
		constexpr std::array<std::string_view, 6> kNames{"trace", "debug", "info", "warn", "error", "off"};
		return kNames.at(std::to_underlying(level));
	}
};

inline std::ostream& operator<<(std::ostream& out, const ExpectedRecord& record) {
	return out << record.describe();
}

/// @brief The record a call `Channel::<level>(format, …)` leaves.
template <class Channel, deluge::site::fixed_string F>
ExpectedRecord expect_record(deluge::log::Level level, deluge::site::fmt<F> /*format*/) {
	return {.channel = std::string{Channel::kName}, .level = level, .format = std::string{F.view()}, .fields = {}};
}

namespace detail {

/// @brief Whether two field values are equal; integers by value, whatever their signedness.
inline bool same_value(const deluge::log::Value& got, const deluge::log::Value& want) {
	const auto as_wide = [](const deluge::log::Value& v) -> std::optional<__int128> {
		if (const auto* u = std::get_if<std::uint64_t>(&v)) {
			return static_cast<__int128>(*u);
		}
		if (const auto* i = std::get_if<std::int64_t>(&v)) {
			return static_cast<__int128>(*i);
		}
		return std::nullopt;
	};
	if (const auto g = as_wide(got), w = as_wide(want); g && w) {
		return *g == *w;
	}
	return got == want;
}

inline bool matches(const deluge::log::Record& r, const ExpectedRecord& want) {
	if (r.channel() != want.channel || r.level() != want.level || r.format() != want.format) {
		return false;
	}
	return std::ranges::all_of(want.fields, [&r](const auto& field) {
		const auto got = r.field(field.first);
		return got.has_value() && same_value(*got, field.second);
	});
}

} // namespace detail

/// @brief Matches a list of records holding one that an @ref ExpectedRecord describes. A failure lists every record.
class ContainRecord : public CppSpec::Matchers::MatcherBase<std::span<const deluge::log::Record>, ExpectedRecord> {
public:
	ContainRecord(CppSpec::Expectation<std::span<const deluge::log::Record>>& expectation, ExpectedRecord want)
	    : MatcherBase(expectation, std::move(want)) {}

	std::string verb() override { return "contain the record"; }
	std::string description() override { return "contain " + expected().describe(); }
	std::string failure_message() override { return "expected to " + description() + "; got:\n" + listing(); }
	std::string failure_message_when_negated() override {
		return "expected not to " + description() + "; got:\n" + listing();
	}
	bool match() override {
		return std::ranges::any_of(actual(), [this](const auto& r) { return detail::matches(r, expected()); });
	}

private:
	std::string listing() {
		std::string out;
		for (const auto& r : actual()) {
			out += std::format("  [{} {}] {}\n", ExpectedRecord::level_name(r.level()), r.channel(), r.text());
		}
		return out.empty() ? "  (no records)\n" : out;
	}
};

} // namespace deluge::test::matchers

namespace deluge::log {

/// @brief A record as CppSpec prints it: `[level channel] text`. Here, beside its type for argument-dependent lookup.
inline std::ostream& operator<<(std::ostream& out, const Record& record) {
	return out << std::format("[{} {}] {}", deluge::test::matchers::ExpectedRecord::level_name(record.level()),
	                          record.channel(), record.text());
}

} // namespace deluge::log

namespace CppSpec {

/// @brief `to_contain_record(expect(logs.records()), expect_record<chan>(level, "…"_f))`: one of the records is it.
inline void to_contain_record(Expectation<std::span<const deluge::log::Record>>& expectation,
                              deluge::test::matchers::ExpectedRecord want, std::string msg = "") {
	deluge::test::matchers::ContainRecord(expectation, std::move(want)).set_message(std::move(msg)).run();
}
inline void to_contain_record(Expectation<std::span<const deluge::log::Record>>&& expectation,
                              deluge::test::matchers::ExpectedRecord want, std::string msg = "") {
	to_contain_record(expectation, std::move(want), std::move(msg));
}

} // namespace CppSpec
