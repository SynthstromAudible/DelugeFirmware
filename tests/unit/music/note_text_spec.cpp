// deluge.music.western's note_text: a note's name as a screen or a file name writes it.
#include <cppspec.hpp>

#include "support/matchers/contract_matchers.h"
#include "support/spec_main.h"

import std.compat;
import deluge.music.western;

using namespace deluge::music::western;
using namespace std::string_literals;
using deluge::test::matchers::calling;

namespace {

constexpr char kGlyph = '\x81'; // the OLED font's flat sign

std::string text_of(int32_t note, Spelling spelling = Spelling::Sharps, NoteTextStyle style = {.flat_sign = kGlyph}) {
	std::array<char, kNoteTextSize> out{};
	return std::string{note_text(out, note, spelling, style)};
}

constexpr bool names_at_compile_time() {
	std::array<char, kNoteTextSize> out{};
	return note_text(out, 61, Spelling::Flats, {.flat_sign = 'b'}) == "Db3";
}

} // namespace

static_assert(names_at_compile_time());

// clang-format off
describe note_text_group("note_text", ${
	it("names middle C C3, and a black key with the spelling's sign", _ {
		expect(text_of(60)).to_equal("C3"s);
		expect(text_of(63)).to_equal("D#3"s);
		expect(text_of(61, Spelling::Flats)).to_equal("D\x81" "3"s);
		expect(text_of(61, Spelling::Flats, {.flat_sign = 'b'})).to_equal("Db3"s);
	});

	it("leaves the octave off when asked", _ {
		expect(text_of(60, Spelling::Sharps, {.flat_sign = kGlyph, .octave = false})).to_equal("C"s);
		expect(text_of(1, Spelling::Flats, {.flat_sign = 'b', .octave = false})).to_equal("Db"s);
		expect(text_of(1, Spelling::Sharps, {.flat_sign = 'b', .octave = false})).to_equal("C#"s);
		expect(text_of(70, Spelling::Flats, {.flat_sign = 'b', .octave = false})).to_equal("Bb"s);
		expect(text_of(64, Spelling::Flats, {.flat_sign = 'b', .octave = false})).to_equal("E"s);
	});

	it("writes a name without its octave into a buffer of kNoteNameTextSize", _ {
		std::array<char, kNoteNameTextSize> out{};
		expect(std::string{note_text(out, 1, Spelling::Sharps, {.flat_sign = kGlyph, .octave = false})}).to_equal("C#"s);
		expect(out[2]).to_equal('\0');
	});

	it("refuses a buffer too small for the text its style asks for", _ {
		std::array<char, kNoteTextSize - 1> short_of_octave{};
		to_violate_contract(expect(calling([&] { (void)note_text(short_of_octave, 60, Spelling::Sharps, {.flat_sign = kGlyph}); })));
		std::array<char, kNoteNameTextSize - 1> short_of_name{};
		to_violate_contract(expect(calling([&] {
			(void)note_text(short_of_name, 1, Spelling::Sharps, {.flat_sign = kGlyph, .octave = false});
		})));
	});

	it("floors the octave below note 0", _ {
		expect(text_of(0)).to_equal("C-2"s);
		expect(text_of(11)).to_equal("B-2"s);
		expect(text_of(-1)).to_equal("B-3"s);
		expect(text_of(-12)).to_equal("C-3"s);
		expect(text_of(-13)).to_equal("B-4"s);
		expect(text_of(-86)).to_equal("A#-10"s);
	});

	it("names every int32_t note without overflow", _ {
		expect(text_of(std::numeric_limits<int32_t>::min())).to_equal("E-178956973"s);
		expect(text_of(std::numeric_limits<int32_t>::min() + 2)).to_equal("F#-178956973"s);
		expect(text_of(std::numeric_limits<int32_t>::max())).to_equal("G178956968"s);
	});
});
// clang-format on

DELUGE_SPEC(note_text_spec, note_text_group)
