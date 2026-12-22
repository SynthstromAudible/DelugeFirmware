#include "util/string.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>

import deluge.music.western;

#include <cppspec.hpp>

extern "C" void putchar_(char c) {
	putchar(c);
}

// clang-format off
describe string("deluge::string", ${
	using namespace deluge;
	using namespace std::literals;
	context("fromInt", _ {
		it("converts an integer into a string", _ {
			expect(string::fromInt(42)).to_equal("42"s);
		});

		it("left-pads with '0's", _ {
			expect(string::fromInt(42, 3)).to_equal("042"s);
		});

		it("converts zero", _ {
			expect(string::fromInt(0)).to_equal("0"s);
			expect(string::fromInt(0, 3)).to_equal("000"s);
		});

		it("pads a negative number after its sign", _ {
			expect(string::fromInt(-7)).to_equal("-7"s);
			expect(string::fromInt(-7, 3)).to_equal("-007"s);
		});

		it("converts the extremes", _ {
			expect(string::fromInt(INT32_MAX)).to_equal("2147483647"s);
			expect(string::fromInt(INT32_MIN)).to_equal("-2147483648"s);
		});

		it("never shortens a number longer than the padding", _ {
			expect(string::fromInt(12345, 3)).to_equal("12345"s);
		});
	});

	context("fromFloat", _ {
		it("converts a float into a string", _ {
			expect(string::fromFloat(3.14, 2)).to_equal("3.14"s);
		});

		it("rounds to the given precision", _ {
			expect(string::fromFloat(3.14159, 3)).to_equal("3.142"s);
		});
	});

	context("fromSlot", _ {
		it("converts a slot and sub-slot into a string", _ {
			expect(string::fromSlot(3, 1)).to_equal("3B"s);
		});

		it("left-pads the slot with '0's", _ {
			expect(string::fromSlot(3, 1, 3)).to_equal("003B"s);
		});
	});

});

CPPSPEC_SPEC(string);
