#include "music/key.h"
#include "music/pitch_class_set.h"
#include "music/scales.h"
#include "music/western/accidental_display.h"
#include "music/western/spelling.h"

#include "mock_panic.h"

#include <cppspec.hpp>

#include <array>
#include <cstdint>
#include <optional>

using namespace deluge::music;
using namespace deluge::music::western;

namespace {

SpelledKey key_of(int16_t root, PitchClassSet scale) {
	Key key;
	key.root = root;
	key.mode = scale;
	return SpelledKey{key};
}

const PitchClassSet kMajor{0, 2, 4, 5, 7, 9, 11};

bool same(std::optional<PitchRange> range, int32_t first, int32_t last) {
	return range.has_value() && range->first == first && range->last == last;
}

} // namespace

// clang-format off
describe accidental_display("what the clip view shows of accidentals, and what a press on one means", ${
	it("hides C# behind the C row in C major, a sharp key", _ {
		expect(same(hidden_pitches(key_of(0, kMajor), 60), 61, 61)).to_equal(true);
		expect(hidden_pitches(key_of(0, kMajor), 64).has_value()).to_equal(false); // E: F is a semitone above
	});

	it("hides Db behind the D row in F major, a flat key", _ {
		expect(same(hidden_pitches(key_of(5, kMajor), 62), 61, 61)).to_equal(true);
		expect(hidden_pitches(key_of(5, kMajor), 65).has_value()).to_equal(false); // F, a semitone above E
	});

	it("hides two semitones behind one row of a pentatonic scale", _ {
		expect(same(hidden_pitches(key_of(0, PitchClassSet{0, 2, 4, 7, 9}), 64), 65, 66)).to_equal(true);
	});

	it("gives a square shared by an in-scale note and an accidental to the in-scale note", _ {
		const std::array<int32_t, 1> c_sharp{61};
		expect(pressed_pitch(60, {.row_note = true, .hidden_pitches_with_note = c_sharp})).to_equal(60);
	});

	it("gives a square holding only an accidental to the accidental", _ {
		const std::array<int32_t, 1> c_sharp{61};
		expect(pressed_pitch(60, {.row_note = false, .hidden_pitches_with_note = c_sharp})).to_equal(61);
	});

	it("gives an empty square to the row's own pitch, for a new note", _ {
		expect(pressed_pitch(60, {.row_note = false, .hidden_pitches_with_note = {}})).to_equal(60);
	});

	it("refuses a semitone move onto another note, or out of range, and allows it onto an empty square", _ {
		const std::array<HeldNote, 1> held{HeldNote{.pitch = 60, .pos = 0, .length = 24}};
		const auto d_sharp_at_0 = [](int32_t pitch, int32_t pos, int32_t) { return pitch == 61 && pos == 0; };
		const auto nothing = [](int32_t, int32_t, int32_t) { return false; };
		expect(can_move_semitone(held, 1, d_sharp_at_0)).to_equal(false);
		expect(can_move_semitone(held, -1, d_sharp_at_0)).to_equal(true);
		const std::array<HeldNote, 1> top{HeldNote{.pitch = 127, .pos = 0, .length = 24}};
		expect(can_move_semitone(top, 1, nothing)).to_equal(false);
	});
});
// clang-format on

CPPSPEC_SPEC(accidental_display)
