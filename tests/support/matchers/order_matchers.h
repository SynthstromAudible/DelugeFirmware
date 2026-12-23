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

#include <compare>
#include <format>
#include <functional>
#include <string>
#include <string_view>
#include <utility>

#include "cppspec.hpp"

/// @file
/// @brief Matchers over an order of names: `expect("SONG2.XML").to(sort_before("SONG10.XML", order))`, where `order`
///        is any three-way comparison of two names. A failure names both names and the way they did sort.
namespace deluge::test::matchers {

/// @brief A three-way comparison of two names.
using NameCompare = std::function<std::weak_ordering(std::string_view, std::string_view)>;

namespace detail {
/// @brief How a name sorts against another, as a matcher's words say it.
[[nodiscard]] inline std::string_view sorts(std::weak_ordering order) {
	if (order < 0) {
		return "before";
	}
	return order > 0 ? "after" : "with";
}
} // namespace detail

/// @brief Matches a name that sorts before, with or after another under a comparison. Built for the name's type
///        (a string literal, a `std::string_view`, a `std::string`) by @ref sort_before, @ref sort_with and
///        @ref sort_after.
template <typename A>
class Sort : public CppSpec::Matchers::MatcherBase<A, std::string> {
public:
	Sort(CppSpec::Expectation<A>& expectation, std::string other, std::weak_ordering want, NameCompare compare)
	    : CppSpec::Matchers::MatcherBase<A, std::string>(expectation, std::move(other)), want_(want),
	      compare_(std::move(compare)) {}
	std::string verb() override { return "sort"; }
	std::string description() override { return std::format("sort {} \"{}\"", detail::sorts(want_), this->expected()); }
	std::string failure_message() override {
		return std::format("expected \"{}\" to {}; it sorted {}", name(), description(), detail::sorts(got_));
	}
	std::string failure_message_when_negated() override {
		return std::format("expected \"{}\" not to {}", name(), description());
	}
	bool match() override {
		got_ = compare_(name(), this->expected());
		return got_ == want_;
	}

private:
	std::weak_ordering want_;
	NameCompare compare_;
	std::weak_ordering got_ = std::weak_ordering::equivalent;

	[[nodiscard]] std::string_view name() { return std::string_view{this->actual()}; }
};

/// @brief `expect(a).to(sort_before(b, compare))`: @p compare puts the name before @p other.
inline auto sort_before(std::string other, NameCompare compare) {
	return CppSpec::matcher<Sort>(std::move(other), std::weak_ordering::less, std::move(compare));
}

/// @brief `expect(a).to(sort_with(b, compare))`: @p compare finds the name and @p other equivalent.
inline auto sort_with(std::string other, NameCompare compare) {
	return CppSpec::matcher<Sort>(std::move(other), std::weak_ordering::equivalent, std::move(compare));
}

/// @brief `expect(a).to(sort_after(b, compare))`: @p compare puts the name after @p other.
inline auto sort_after(std::string other, NameCompare compare) {
	return CppSpec::matcher<Sort>(std::move(other), std::weak_ordering::greater, std::move(compare));
}

} // namespace deluge::test::matchers
