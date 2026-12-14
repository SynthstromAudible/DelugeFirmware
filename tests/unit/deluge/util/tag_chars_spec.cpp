// util/audio_format_helpers.h's tag readers: a name's first four chars as charsToIntegerConstant packs them, and
// whether a value starts "0x", read by byte from any address (main #5429: the cast reads they replace were misaligned
// and type-punned).
#include "util/audio_format_helpers.h"

#include <array>
#include <cstdint>
#include <cstring>

#include "cppspec.hpp"
#include "support/spec_main.h"

// clang-format off
describe tag_chars_group("tag name chars", ${
	it("packs a name's first four chars as charsToIntegerConstant does, from an unaligned address", _ {
		alignas(4) std::array<char, 16> buffer{};
		std::memcpy(buffer.data() + 1, "xScroll", 8); // one past a word boundary
		expect(first_four_chars(buffer.data() + 1)).to_equal(charsToIntegerConstant('x', 'S', 'c', 'r'));
		expect(first_four_chars(buffer.data() + 5)).to_equal(uint32_t{0x006c6c6f}); // "oll\0"
	});
	it("reads a short name only up to its end, the rest zero", _ {
		expect(first_four_chars("ab")).to_equal(charsToIntegerConstant('a', 'b', '\0', '\0'));
		expect(first_four_chars("")).to_equal(uint32_t{0});
	});
	it("says whether a value starts \"0x\", from an unaligned address", _ {
		alignas(4) std::array<char, 8> buffer{};
		std::memcpy(buffer.data() + 1, "0x1F", 5);
		expect(starts_hex(buffer.data() + 1)).to_equal(true);
		expect(starts_hex("0X1F")).to_equal(false);
		expect(starts_hex("1x")).to_equal(false);
		expect(starts_hex("0")).to_equal(false);
	});
});

DELUGE_SPEC(tag_chars_spec, tag_chars_group)
