#include "mock_panic.h"
#include "support/freeze_count.h"
#include "support/printers/pitch_class_set_printer.h"
#include "support/scale_presets.h"

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

import deluge.music.core;

#include <cppspec.hpp>

using namespace deluge::music;

namespace {

constexpr int32_t kFirstNote = -24;
constexpr int32_t kLastNote = 48;
constexpr int32_t kFirstStepped = -14;
constexpr int32_t kLastStepped = 26;

/// @brief @p f of each note from @p first to @p last.
template <typename F>
std::vector<int32_t> over(int32_t first, int32_t last, F f) {
	std::vector<int32_t> out;
	for (int32_t note = first; note <= last; ++note) {
		out.push_back(f(note));
	}
	return out;
}

const PitchClassSet kMajor{0, 2, 4, 5, 7, 9, 11};
const PitchClassSet kPentatonicMinor{0, 3, 5, 7, 10};

} // namespace

// clang-format off
describe key("PitchClassSet, the preset scales, Key and ScaleMapper", ${
	it("holds the notes it is given", _ {
		PitchClassSet major{0, 2, 4, 5, 7, 9, 11};
		expect(static_cast<int>(major.count())).to_equal(7);
		expect(major.contains(4)).to_equal(true);
		expect(major.contains(3)).to_equal(false);
	});

	it("names the major preset as the scale of the major note set", _ {
		expect(built_in_scales().match(PitchClassSet{0, 2, 4, 5, 7, 9, 11})).to_equal(std::optional{deluge::test::preset("major")});
	});

	it("places a note by its interval above the key's root", _ {
		const Key key{.mode = PitchClassSet{0}, .root = 9};
		expect(static_cast<int>(key.interval_of(9 + 12 + 4))).to_equal(4);
		expect(static_cast<int>(key.interval_of(9 - 1))).to_equal(11);
	});

	// Recorded from Key::getYVisualFromYNote/getYNoteFromYVisual(_, true) before Key replaced it.
	it("keeps today's positions for roots outside the octave", _ {
		const Key high{.mode = kMajor, .root = 14};
		expect(over(kFirstNote, kLastNote, [&](int32_t n) { return high.scale_position(n); })).to_equal(std::vector<int32_t>{
		    -9, -8, -7, -7, -6, -6, -5, -4, -4, -3, -3, -2, -2, -1, 0, 0, 1, 1,
		    2, 3, 3, 4, 4, 5, 5, 6, 7, 7, 8, 8, 9, 10, 10, 11, 11, 12,
		    12, 13, 14, 14, 15, 15, 16, 17, 17, 18, 18, 19, 19, 20, 21, 21, 22, 22,
		    23, 24, 24, 25, 25, 26, 26, 27, 28, 28, 29, 29, 30, 31, 31, 32, 32, 33,
		    33});
		expect(over(kFirstNote, kLastNote, [&](int32_t p) { return high.note_at(p); })).to_equal(std::vector<int32_t>{
		    -51, -49, -47, -46, -44, -42, -41, -39, -37, -35, -34, -32, -30, -29, -27, -25, -23, -22,
		    -20, -18, -17, -15, -13, -11, -10, -8, -6, -5, -3, -1, 1, 2, 4, 6, 7, 9,
		    11, 13, 14, 16, 18, 19, 21, 23, 25, 26, 28, 30, 31, 33, 35, 37, 38, 40,
		    42, 43, 45, 47, 49, 50, 52, 54, 55, 57, 59, 61, 62, 64, 66, 67, 69, 71,
		    73});
		const Key low{.mode = kMajor, .root = -3};
		expect(over(kFirstNote, kLastNote, [&](int32_t n) { return low.scale_position(n); })).to_equal(std::vector<int32_t>{
		    -16, -15, -14, -14, -13, -13, -12, -12, -11, -10, -10, -9, -9, -8, -7, -7, -6, -6,
		    -5, -5, -4, -3, -3, -2, -2, -1, 0, 0, 1, 1, 2, 2, 3, 4, 4, 5,
		    5, 6, 7, 7, 8, 8, 9, 9, 10, 11, 11, 12, 12, 13, 14, 14, 15, 15,
		    16, 16, 17, 18, 18, 19, 19, 20, 21, 21, 22, 22, 23, 23, 24, 25, 25, 26,
		    26});
		expect(over(kFirstNote, kLastNote, [&](int32_t p) { return low.note_at(p); })).to_equal(std::vector<int32_t>{
		    -39, -37, -35, -34, -32, -30, -28, -27, -25, -23, -22, -20, -18, -16, -15, -13, -11, -10,
		    -8, -6, -4, -3, -1, 1, 2, 4, 6, 8, 9, 11, 13, 14, 16, 18, 20, 21,
		    23, 25, 26, 28, 30, 32, 33, 35, 37, 38, 40, 42, 44, 45, 47, 49, 50, 52,
		    54, 56, 57, 59, 61, 62, 64, 66, 68, 69, 71, 73, 74, 76, 78, 80, 81, 83,
		    85});
	});

	// Recorded from Key::incrementYNoteInKey/incrementYNoteNoKey(_, ±1, inOctave) before Key replaced it.
	it("steps in key up and down, wrapping within the octave or not", _ {
		const Key key{.mode = kPentatonicMinor, .root = 2};
		auto in_key = [&](Direction d, Wrap w) {
			return over(kFirstStepped, kLastStepped, [&](int32_t n) { return key.step_in_key(n, d, w); });
		};
		auto chromatic = [&](Direction d, Wrap w) {
			return over(kFirstStepped, kLastStepped, [&](int32_t n) { return key.step_chromatic(n, d, w); });
		};
		expect(in_key(Direction::Up, Wrap::None)).to_equal(std::vector<int32_t>{
		    -12, -12, -10, -10, -7, -7, -7, -5, -5, -3, -3, 0, 0, 0, 2, 2, 5, 5,
		    5, 7, 7, 9, 9, 12, 12, 12, 14, 14, 17, 17, 17, 19, 19, 21, 21, 24,
		    24, 24, 26, 26, 29});
		expect(chromatic(Direction::Up, Wrap::None)).to_equal(std::vector<int32_t>{
		    -13, -12, -11, -10, -9, -8, -7, -6, -5, -4, -3, -2, -1, 0, 1, 2, 3, 4,
		    5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22,
		    23, 24, 25, 26, 27});
		expect(in_key(Direction::Up, Wrap::Octave)).to_equal(std::vector<int32_t>{
		    -12, -12, -22, -22, -7, -7, -7, -5, -5, -3, -3, 0, 0, 0, -10, -10, 5, 5,
		    5, 7, 7, 9, 9, 12, 12, 12, 2, 2, 17, 17, 17, 19, 19, 21, 21, 24,
		    24, 24, 14, 14, 29});
		expect(chromatic(Direction::Up, Wrap::Octave)).to_equal(std::vector<int32_t>{
		    -13, -12, -11, -22, -9, -8, -7, -6, -5, -4, -3, -2, -1, 0, 1, -10, 3, 4,
		    5, 6, 7, 8, 9, 10, 11, 12, 13, 2, 15, 16, 17, 18, 19, 20, 21, 22,
		    23, 24, 25, 14, 27});
		expect(in_key(Direction::Down, Wrap::None)).to_equal(std::vector<int32_t>{
		    -17, -17, -15, -15, -12, -12, -12, -10, -10, -7, -7, -5, -5, -5, -3, -3, 0, 0,
		    0, 2, 2, 5, 5, 7, 7, 7, 9, 9, 12, 12, 12, 14, 14, 17, 17, 19,
		    19, 19, 21, 21, 24});
		expect(chromatic(Direction::Down, Wrap::None)).to_equal(std::vector<int32_t>{
		    -15, -14, -13, -12, -11, -10, -9, -8, -7, -6, -5, -4, -3, -2, -1, 0, 1, 2,
		    3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20,
		    21, 22, 23, 24, 25});
		expect(in_key(Direction::Down, Wrap::Octave)).to_equal(std::vector<int32_t>{
		    -17, -17, -15, -15, 0, 0, 0, -10, -10, -7, -7, -5, -5, -5, -3, -3, 12, 12,
		    12, 2, 2, 5, 5, 7, 7, 7, 9, 9, 24, 24, 24, 14, 14, 17, 17, 19,
		    19, 19, 21, 21, 36});
		expect(chromatic(Direction::Down, Wrap::Octave)).to_equal(std::vector<int32_t>{
		    -15, -14, -13, -12, 1, -10, -9, -8, -7, -6, -5, -4, -3, -2, -1, 0, 13, 2,
		    3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 25, 14, 15, 16, 17, 18, 19, 20,
		    21, 22, 23, 24, 37});
	});

	// Recorded from Key::mayMoveModeNote before Key replaced it.
	it("lets a mode note shift only into a free step", _ {
		auto answers = [](PitchClassSet mode, int8_t offset) {
			const Key key{.mode = mode, .root = 0};
			std::vector<bool> out;
			for (int16_t position = 0; position < mode.count(); ++position) {
				out.push_back(key.can_shift_mode_note(position, offset));
			}
			return out;
		};
		expect(answers(kMajor, 1)).to_equal(std::vector<bool>{true, true, false, true, true, true, false});
		expect(answers(kMajor, -1)).to_equal(std::vector<bool>{false, true, true, false, true, true, true});
		const PitchClassSet crowded{0, 1, 3, 4, 10, 11};
		expect(answers(crowded, 1)).to_equal(std::vector<bool>{false, true, false, true, false, false});
		expect(answers(crowded, -1)).to_equal(std::vector<bool>{false, false, true, false, true, false});
	});

	it("names its preset scale", _ {
		const Key key{.mode = PitchClassSet{0, 2, 4, 5, 7, 9, 11}, .root = 0};
		expect(key.scale_in(built_in_scales())).to_equal(built_in_scales().find("major"));
	});

	it("shifts each degree by its offset, its target the source moved", _ {
		const PitchClassSet major{0, 2, 4, 5, 7, 9, 11};
		std::array<int8_t, PitchClassSet::kSize> by{};
		by[2] = -1; // E to Eb
		const ScaleChange change = ScaleChange::shifting(major, by);
		expect(static_cast<int>(change.offset(2))).to_equal(-1);
		expect(change.target()).to_equal(PitchClassSet{0, 2, 3, 5, 7, 9, 11});
		expect(change.is_identity()).to_be_false();
		const deluge::test::ExpectFreeze expected;
		deluge::test::clear_freeze();
		ScaleChange outside{major, major};
		outside.set_offset(PitchClassSet::kSize, 1);
		expect(deluge::test::last_freeze()).to_equal(std::string{"SC01"});
	});

	it("maps the notes in use from major to pentatonic", _ {
		ScaleMapper mapper;
		const PitchClassSet major{0, 2, 4, 5, 7, 9, 11};
		const PitchClassSet pentatonic{0, 2, 4, 7, 9};
		const std::optional<ScaleChange> change = mapper.change(PitchClassSet{0, 4, 7}, major, pentatonic);
		expect(change.has_value()).to_be_true();
		expect(change->source()).to_equal(major);
		expect(change->target()).to_equal(pentatonic);
		expect(change->apply_to(PitchClassSet{0, 4, 7})).to_equal(PitchClassSet{0, 4, 7});
	});

	// Today's mapper returned false for both inputs below.
	it("reports no change where today's mapper returned false: the notes in use do not fit the target scale", _ {
		// Five notes, but the root is always implied: transposing another note onto the root maps many to one.
		ScaleMapper mapper;
		const PitchClassSet major{0, 2, 4, 5, 7, 9, 11};
		const PitchClassSet pentatonic{0, 2, 4, 7, 9};
		const deluge::test::ExpectFreeze expected;
		deluge::test::clear_freeze();
		expect(mapper.change(PitchClassSet{2, 4, 7, 9, 11}, major, pentatonic).has_value()).to_be_false();
		expect(deluge::test::last_freeze()).to_equal(std::string{"SM01"});
	});

	it("reports no change where today's mapper returned false: a note in use is not in the source scale", _ {
		ScaleMapper mapper;
		const PitchClassSet major{0, 2, 4, 5, 7, 9, 11};
		const PitchClassSet pentatonic{0, 2, 4, 7, 9};
		const deluge::test::ExpectFreeze expected;
		deluge::test::clear_freeze();
		expect(mapper.change(PitchClassSet{3}, major, pentatonic).has_value()).to_be_false();
		expect(deluge::test::last_freeze()).to_equal(std::string{"SM01"});
	});
});

CPPSPEC_SPEC(key)
