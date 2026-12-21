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

#include <format>
#include <functional>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>
#include <utility>

#include "cppspec.hpp"

import deluge.base.contract;

/// @file
/// @brief Matchers over contract violations: `to_violate_contract(expect(calling([&] { … })), "E380 voice 7 gone")`.
///        The call runs inside an ExpectViolation scope, so a failed check throws its Violation to the matcher instead
///        of aborting the spec run. A check inside a `noexcept` function still terminates: the throw cannot leave it.
namespace deluge::test::matchers {

/// @brief A call a spec expects to violate a contract, or not: what `calling` wraps for `expect`.
struct Call {
	std::function<void()> body;

	/// @brief Run the call. @return its violation, or nothing when every check held.
	[[nodiscard]] std::optional<deluge::contract::Violation> run() const {
		try {
			const deluge::contract::ExpectViolation scope;
			body();
		} catch (const deluge::contract::Violation& violation) {
			return violation;
		}
		return std::nullopt;
	}
};

/// @brief @p body, for `expect`: `expect(calling([&] { set.at(3); }))`.
inline Call calling(std::function<void()> body) {
	return Call{std::move(body)};
}

inline std::ostream& operator<<(std::ostream& out, const Call& /*call*/) {
	return out << "the call";
}

/// @brief Matches a call whose checks fail, and, given a text, whose violation's rendered message is that text.
class ViolateContract : public CppSpec::Matchers::MatcherBase<Call, std::optional<std::string>> {
public:
	ViolateContract(CppSpec::Expectation<Call>& expectation, std::optional<std::string> text)
	    : MatcherBase(expectation, std::move(text)) {}

	std::string verb() override { return "violate a contract"; }
	std::string description() override {
		return expected().has_value() ? std::format("violate a contract with \"{}\"", *expected())
		                              : std::string{"violate a contract"};
	}
	std::string failure_message() override { return "expected the call to " + description() + "; " + got(); }
	std::string failure_message_when_negated() override {
		return "expected the call not to " + description() + "; " + got();
	}
	bool match() override {
		violation_ = actual().run();
		return violation_.has_value() && (!expected().has_value() || violation_->text == *expected());
	}

private:
	std::optional<deluge::contract::Violation> violation_;

	[[nodiscard]] std::string got() const {
		return violation_.has_value() ? std::format("it violated with \"{}\"", violation_->text)
		                              : std::string{"every check held"};
	}
};

} // namespace deluge::test::matchers

namespace CppSpec {

/// @brief `to_violate_contract(expect(calling(f)))`: a check in @p f fails.
inline void to_violate_contract(Expectation<deluge::test::matchers::Call>& expectation) {
	deluge::test::matchers::ViolateContract(expectation, std::nullopt).run();
}
inline void to_violate_contract(Expectation<deluge::test::matchers::Call>&& expectation) {
	to_violate_contract(expectation);
}

/// @brief `to_violate_contract(expect(calling(f)), "text")`: a check in @p f fails with the message @p text.
inline void to_violate_contract(Expectation<deluge::test::matchers::Call>& expectation, std::string_view text,
                                std::string msg = "") {
	deluge::test::matchers::ViolateContract(expectation, std::string{text}).set_message(std::move(msg)).run();
}
inline void to_violate_contract(Expectation<deluge::test::matchers::Call>&& expectation, std::string_view text,
                                std::string msg = "") {
	to_violate_contract(expectation, text, std::move(msg));
}

} // namespace CppSpec
