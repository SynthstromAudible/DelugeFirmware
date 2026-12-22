// deluge.base.text.utf8: strict UTF-8, the rule Rust's core::str::from_utf8 applies, so the audio loader's admission
// check and the Rust side agree on which paths load.
#include <cppspec.hpp>

#include "support/spec_main.h"

import std;
import deluge.base.text.utf8;

namespace text = deluge::base::text;

namespace {

/// Matches bytes that are well-formed UTF-8, by `is_valid_utf8`; a failure prints them in hexadecimal.
class BeValidUtf8 : public CppSpec::Matchers::MatcherBase<std::string_view, bool> {
public:
	explicit BeValidUtf8(CppSpec::Expectation<std::string_view>& expectation) : MatcherBase(expectation, true) {}
	std::string verb() override { return "be valid UTF-8"; }
	std::string description() override { return "be valid UTF-8"; }
	std::string failure_message() override { return std::format("expected {} to be valid UTF-8", bytes()); }
	std::string failure_message_when_negated() override {
		return std::format("expected {} not to be valid UTF-8", bytes());
	}
	bool match() override { return text::is_valid_utf8(actual()); }

private:
	[[nodiscard]] std::string bytes() {
		std::string out{"the bytes"};
		for (const char c : actual()) {
			out += std::format(" {:02X}", static_cast<unsigned char>(c));
		}
		return actual().empty() ? std::string{"no bytes"} : out;
	}
};

auto be_valid_utf8() {
	return CppSpec::matcher<BeValidUtf8>();
}

/// The bytes of a literal, as `expect` takes them (a literal with a NUL in it keeps its full length).
template <std::size_t N>
std::string_view bytes(const char (&literal)[N]) {
	return {literal, N - 1};
}

} // namespace

static_assert(text::is_valid_utf8("SAMPLES/KICK.WAV"));
static_assert(!text::is_valid_utf8("\xC0\xAF"));

// clang-format off
describe utf8("deluge.base.text.utf8", ${
	it("accepts ASCII, the empty text and well-formed sequences of each length", _ {
		expect(bytes("")).to(be_valid_utf8());
		expect(bytes("KICK.WAV")).to(be_valid_utf8());
		expect(bytes("caf\xC3\xA9")).to(be_valid_utf8());             // U+00E9
		expect(bytes("\xE2\x82\xAC")).to(be_valid_utf8());            // U+20AC
		expect(bytes("\xF0\x9F\x8E\xB9")).to(be_valid_utf8());        // U+1F3B9
		expect(bytes("\xF4\x8F\xBF\xBF")).to(be_valid_utf8());        // U+10FFFF
		expect(bytes("a\0b")).to(be_valid_utf8());
	});

	it("refuses overlong encodings", _ {
		expect(bytes("\xC0\x80")).not_().to(be_valid_utf8());
		expect(bytes("\xC1\xBF")).not_().to(be_valid_utf8());
		expect(bytes("\xE0\x9F\xBF")).not_().to(be_valid_utf8());
		expect(bytes("\xF0\x8F\xBF\xBF")).not_().to(be_valid_utf8());
	});

	it("refuses surrogates and code points past U+10FFFF", _ {
		expect(bytes("\xED\xA0\x80")).not_().to(be_valid_utf8());
		expect(bytes("\xED\xBF\xBF")).not_().to(be_valid_utf8());
		expect(bytes("\xF4\x90\x80\x80")).not_().to(be_valid_utf8());
		expect(bytes("\xF5\x80\x80\x80")).not_().to(be_valid_utf8());
	});

	it("refuses truncated sequences and stray continuation bytes", _ {
		expect(bytes("\xC3")).not_().to(be_valid_utf8());
		expect(bytes("\xE2\x82")).not_().to(be_valid_utf8());
		expect(bytes("\xF0\x9F\x8E")).not_().to(be_valid_utf8());
		expect(bytes("\x80")).not_().to(be_valid_utf8());
		expect(bytes("a\xBF")).not_().to(be_valid_utf8());
		expect(bytes("\xE2\x28\xA1")).not_().to(be_valid_utf8());
	});
});
// clang-format on

DELUGE_SPEC(utf8_spec, utf8)
