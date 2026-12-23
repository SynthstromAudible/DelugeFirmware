#include "support/spec_main.h"
#include <cppspec.hpp>

import std;
import deluge.base.site;

using namespace deluge::site;
using namespace deluge::site::literals;

namespace {
template <std::size_t N>
consteval ParsedFormat<N + 1> parse(const char (&s)[N]) {
	return parse_format<N + 1>(std::string_view{s, N - 1});
}
} // namespace

// The grammar table; deluge-sdk's `deluge-events` crate (its tests/render.rs) holds the same rows.
describe site_text(
    "deluge.base.site format text", $ {
	    it(
	        "carries the text in the type", _ {
		        constexpr auto f = "loaded {} samples"_f;
		        expect(std::same_as<decltype(f), const fmt<fixed_string{"loaded {} samples"}>>).to_be_true();
	        });

	    it(
	        "parses the shared grammar table", _ {
		        static_assert(parse("plain").count == 0 && parse("plain").error.empty());
		        static_assert(parse("a {} b").count == 1);
		        static_assert(parse("{count:x}").placeholders[0].name == "count");
		        static_assert(parse("{count:x}").placeholders[0].hint == Hint::LowerHex);
		        static_assert(parse("{{}}").count == 0 && parse("{{}}").error.empty());
		        static_assert(parse("{:ms}").placeholders[0].hint == Hint::Millis);
		        static_assert(!parse("}").error.empty());
		        static_assert(!parse("{").error.empty());
		        static_assert(!parse("{1a}").error.empty());
		        static_assert(!parse("{:q}").error.empty());
		        static_assert(!parse("{a} {a}").error.empty());
		        expect(parsed_v<fixed_string{"x {a} {}"}>.count).to_equal(2u);
	        });
    });

DELUGE_SPEC(site_text_spec, site_text)
