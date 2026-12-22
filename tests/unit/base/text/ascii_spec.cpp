// deluge.base.text.ascii: case folding, caseless equality and digit runs for the names a user types and the card holds.
#include <cppspec.hpp>

#include "support/spec_main.h"

import std;
import deluge.base.text.ascii;

namespace text = deluge::base::text;

namespace {

/// Matches a name equal to another but for the case of A to Z, by `caseless_equal`.
template <typename A>
class EqualCaselessly : public CppSpec::Matchers::MatcherBase<A, std::string> {
public:
	EqualCaselessly(CppSpec::Expectation<A>& expectation, std::string other)
	    : CppSpec::Matchers::MatcherBase<A, std::string>(expectation, std::move(other)) {}
	std::string verb() override { return "equal caselessly"; }
	std::string description() override { return std::format("equal \"{}\" but for case", this->expected()); }
	std::string failure_message() override {
		return std::format("expected \"{}\" to {}", std::string_view{this->actual()}, description());
	}
	std::string failure_message_when_negated() override {
		return std::format("expected \"{}\" not to {}", std::string_view{this->actual()}, description());
	}
	bool match() override { return text::caseless_equal(std::string_view{this->actual()}, this->expected()); }
};

auto equal_caselessly(std::string other) {
	return CppSpec::matcher<EqualCaselessly>(std::move(other));
}

/// Matches a text whose every character is a digit, by `all_digits`.
template <typename A>
class BeAllDigits : public CppSpec::Matchers::MatcherBase<A, bool> {
public:
	explicit BeAllDigits(CppSpec::Expectation<A>& expectation)
	    : CppSpec::Matchers::MatcherBase<A, bool>(expectation, true) {}
	std::string verb() override { return "be all digits"; }
	std::string description() override { return "be all digits"; }
	std::string failure_message() override {
		return std::format("expected \"{}\" to be all digits", std::string_view{this->actual()});
	}
	std::string failure_message_when_negated() override {
		return std::format("expected \"{}\" not to be all digits", std::string_view{this->actual()});
	}
	bool match() override { return text::all_digits(std::string_view{this->actual()}); }
};

auto be_all_digits() {
	return CppSpec::matcher<BeAllDigits>();
}

} // namespace

static_assert(text::caseless_equal("Kick", "KICK"));
static_assert(!text::caseless_equal("Kick", "Kick "));
static_assert(text::all_digits("0123"));
static_assert(text::caseless_starts_with("samples/Kick.wav", "SAMPLES/"));

// clang-format off
describe ascii("deluge.base.text.ascii", ${
	it("folds A to Z alone", _ {
		expect(text::to_lower('A')).to_equal('a');
		expect(text::to_lower('Z')).to_equal('z');
		expect(text::to_lower('a')).to_equal('a');
		expect(text::to_lower('@')).to_equal('@');
		expect(text::to_lower('[')).to_equal('[');
		expect(text::to_lower('\xC9')).to_equal('\xC9');
	});

	it("compares names without case", _ {
		expect("a123!").to(equal_caselessly("A123!"));
		expect("").to(equal_caselessly(""));
		expect("hapsf8asg ").to(equal_caselessly("HAPSF8ASG "));
	});

	it("tells names of different lengths or letters apart", _ {
		expect("a123!").not_().to(equal_caselessly("A123! "));
		expect("a123!").not_().to(equal_caselessly("A123"));
		expect("a123!").not_().to(equal_caselessly("A123?"));
		expect("\xC9").not_().to(equal_caselessly("\xE9"));
	});

	it("finds a prefix without case, the whole text and an empty prefix included", _ {
		expect(text::caseless_starts_with("samples/kick.wav", "SAMPLES/")).to_be_true();
		expect(text::caseless_starts_with("SAMPLES", "samples")).to_be_true();
		expect(text::caseless_starts_with("KICK", "")).to_be_true();
		expect(text::caseless_starts_with("SAMPLE", "SAMPLES")).to_be_false();
		expect(text::caseless_starts_with("XSAMPLES", "SAMPLES")).to_be_false();
	});

	it("finds names made of digits, an empty one included", _ {
		expect("1234567890").to(be_all_digits());
		expect("").to(be_all_digits());
		expect("12a").not_().to(be_all_digits());
		expect(" 12").not_().to(be_all_digits());
		expect("/").not_().to(be_all_digits());
		expect(":").not_().to(be_all_digits());
	});
});
// clang-format on

DELUGE_SPEC(ascii_spec, ascii)
