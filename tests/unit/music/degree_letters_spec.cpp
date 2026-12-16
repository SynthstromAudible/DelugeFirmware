#include "music/pitch_class_set.h"
#include "music/scales.h"
#include "music/western/degree_letters.h"
#include "music/western/letter_mapping.h"
#include "music/western/spelling.h"
#include "support/scale_presets.h"

#include "mock_panic.h"

#include <array>

#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>

#include <cppspec.hpp>

using deluge::music::PitchClassSet;
using deluge::music::western::DegreeLetters;
using deluge::music::western::letter_notes;
using deluge::music::western::LetterNotes;
using deluge::music::western::major_note;
using deluge::music::western::spell_letter;
using deluge::music::western::Spelling;

namespace {

/// The letter of @p interval in @p letters, -1 for none, so a spec reads like main's.
int letter(const DegreeLetters& letters, int interval) {
	const std::optional<uint8_t> l = letters[static_cast<size_t>(interval)];
	return l ? *l : -1;
}

int note(const std::array<std::optional<uint8_t>, 7>& notes, int l) {
	const std::optional<uint8_t> n = notes[static_cast<size_t>(l)];
	return n ? *n : -1;
}

/// What is wrong with @p letters as @p scale's: they must be non-decreasing, at most two notes a letter, the root alone
/// on the 1st, each within 2 semitones of the major scale's note of its letter. Empty when nothing is.
std::string insane(PitchClassSet scale, const DegreeLetters& letters) {
	static constexpr int kMajor[7] = {0, 2, 4, 5, 7, 9, 11};
	int prev = -1;
	int uses[7] = {0};
	for (int i = 0; i < 12; i++) {
		const int l = letter(letters, i);
		if (!scale.contains(static_cast<int8_t>(i))) {
			if (l != -1) {
				return "interval " + std::to_string(i) + " is not in the scale but has a letter";
			}
			continue;
		}
		if (l < prev || l > 6) {
			return "letters decrease at " + std::to_string(i);
		}
		prev = l;
		if (++uses[l] > 2) {
			return "three notes on letter " + std::to_string(l);
		}
		if (l == 0 && i != 0) {
			return "a note besides the root on the 1st";
		}
		if (std::abs(i - kMajor[l]) > 2) {
			return "interval " + std::to_string(i) + " is too far from its letter's major note";
		}
	}
	return {};
}

} // namespace

// Ported from main fdfa07dde's tests/unit/scale_tests.cpp (ScaleDegreesTest).
// clang-format off
describe degree_letters("degree letters", ${
	it("letters pentatonic minor 1 b3 4 5 b7", _ {
		const DegreeLetters l = deluge::music::western::degree_letters(PitchClassSet{0, 3, 5, 7, 10}).value();
		expect(letter(l, 0)).to_equal(0);
		expect(letter(l, 3)).to_equal(2);
		expect(letter(l, 5)).to_equal(3);
		expect(letter(l, 7)).to_equal(4);
		expect(letter(l, 10)).to_equal(6);
	});

	it("letters hirajoshi 1 2 b3 5 b6", _ {
		const DegreeLetters l = deluge::music::western::degree_letters(PitchClassSet{0, 2, 3, 7, 8}).value();
		expect(letter(l, 0)).to_equal(0);
		expect(letter(l, 2)).to_equal(1);
		expect(letter(l, 3)).to_equal(2);
		expect(letter(l, 7)).to_equal(4);
		expect(letter(l, 8)).to_equal(5);
	});

	it("letters every preset sanely, and a seven-note scale by index", _ {
		for (const deluge::music::ScaleId s : deluge::music::built_in_scales().ids()) {
			PitchClassSet scale = deluge::music::built_in_scales().get(s).steps;
			const std::optional<DegreeLetters> l = deluge::music::western::degree_letters(scale);
			expect(l.has_value()).to_equal(true);
			expect(insane(scale, *l)).to_equal(std::string{});
			if (scale.count() == 7) {
				for (uint8_t i = 0; i < 7; i++) {
					expect(letter(*l, scale.at(i))).to_equal(static_cast<int>(i));
				}
			}
		}
	});

	it("pins whole tone as 1 2 3 b5 b6 b7 and blues as 1 b3 4 b5 5 b7", _ {
		const PitchClassSet whole{0, 2, 4, 6, 8, 10};
		const DegreeLetters w = deluge::music::western::degree_letters(whole).value();
		expect(insane(whole, w)).to_equal(std::string{});
		expect(letter(w, 0)).to_equal(0);
		expect(letter(w, 2)).to_equal(1);
		expect(letter(w, 4)).to_equal(2);
		expect(letter(w, 6)).to_equal(4);
		expect(letter(w, 8)).to_equal(5);
		expect(letter(w, 10)).to_equal(6);

		const PitchClassSet blues{0, 3, 5, 6, 7, 10};
		const DegreeLetters b = deluge::music::western::degree_letters(blues).value();
		expect(insane(blues, b)).to_equal(std::string{});
		expect(letter(b, 0)).to_equal(0);
		expect(letter(b, 3)).to_equal(2);
		expect(letter(b, 5)).to_equal(3);
		expect(letter(b, 6)).to_equal(4);
		expect(letter(b, 7)).to_equal(4);
		expect(letter(b, 10)).to_equal(6);
	});

	it("letters no scale of more than seven notes", _ {
		expect(deluge::music::western::degree_letters(PitchClassSet{0, 1, 2, 3, 4, 5, 7, 9}).has_value()).to_equal(false);
	});

	it("makes the note nearer the major scale's a letter's primary, the other its secondary", _ {
		const LetterNotes notes = letter_notes(deluge::music::western::degree_letters(PitchClassSet{0, 3, 5, 6, 7, 10}).value());
		expect(note(notes.primary, 4)).to_equal(7);
		expect(note(notes.secondary, 4)).to_equal(6);
		expect(note(notes.primary, 3)).to_equal(5);
		expect(note(notes.secondary, 3)).to_equal(-1);
		expect(note(notes.primary, 1)).to_equal(-1);
	});

	it("spells an interval with the letter below it in sharps and above it in flats", _ {
		expect(static_cast<int>(spell_letter(1, Spelling::Sharps))).to_equal(0); // C#
		expect(static_cast<int>(spell_letter(1, Spelling::Flats))).to_equal(1);  // Db
		expect(static_cast<int>(spell_letter(11, Spelling::Sharps))).to_equal(6);
		expect(static_cast<int>(major_note(4))).to_equal(7);
	});
});
// clang-format on

CPPSPEC_SPEC(degree_letters)
