#include "music/key.h"
#include "music/pitch.h"
#include "music/pitch_class_set.h"
#include "music/scale_change.h"
#include "music/scale_mapper.h"
#include "music/scales.h"
#include "support/scale_presets.h"

#include "support/printers/pitch_class_set_printer.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <random>
#include <utility>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

using namespace deluge::music;

namespace {

std::uniform_int_distribution<int> randomNonRoot(1, 11);
std::uniform_int_distribution<int> randomCoin(0, 1);

PitchClassSet randomScale(uint8_t size, std::mt19937& engine) {
	PitchClassSet scale;
	scale.add(0);
	if (size > 6) {
		scale.fill();
	}
	while (scale.count() != size) {
		uint8_t note = randomNonRoot(engine);
		if (scale.count() < size && !scale.contains(note)) {
			scale.add(note);
		}
		else if (scale.count() > size && scale.contains(note)) {
			scale.remove(note);
		}
	}
	return scale;
}

PitchClassSet randomNotesIn(PitchClassSet scale, std::mt19937& engine) {
	PitchClassSet notes;
	// At least one note!
	while (notes.empty()) {
		for (const uint8_t note : scale) {
			if (randomCoin(engine)) {
				notes.add(note);
			}
		}
	}
	return notes;
}

std::vector<int> randomWorklist(int start, int end, std::mt19937& engine) {
	std::vector<int> worklist(end - start);
	for (int i = start; i < end; i++) {
		worklist[i - start] = i;
	}
	std::shuffle(worklist.begin(), worklist.end(), engine);
	return worklist;
}

/// A ScaleMapper with a PitchClassSet straight after it, to see a write past the mapper's end.
struct GuardedScaleMapper {
	ScaleMapper mapper;
	PitchClassSet after;
};
static_assert(offsetof(GuardedScaleMapper, after) == sizeof(ScaleMapper));

} // namespace

// clang-format off
describe note_set_group("note set", ${
	it("init", _ {
		PitchClassSet notes;
		expect(notes.kSize).to_equal(12);
		for (int i = 0; i < notes.kSize; i++) {
			expect(notes.contains(i)).to_be_false();
		}
	});

	it("list constructor adds each listed note", _ {
		PitchClassSet notes = PitchClassSet({0, 1, 4, 11});
		expect(notes.count()).to_equal(4);
		expect(static_cast<int>(notes.at(0))).to_equal(0);
		expect(static_cast<int>(notes.at(1))).to_equal(1);
		expect(static_cast<int>(notes.at(2))).to_equal(4);
		expect(static_cast<int>(notes.at(3))).to_equal(11);
	});

	it("add", _ {
		PitchClassSet notes;
		notes.add(7);
		for (int i = 0; i < notes.kSize; i++) {
			expect(notes.contains(i)).to_equal(i == 7);
		}
	});

	it("fill", _ {
		PitchClassSet notes;
		notes.fill();
		for (int i = 0; i < notes.kSize; i++) {
			expect(notes.contains(i)).to_be_true();
		}
	});

	it("count", _ {
		PitchClassSet notes;
		expect(notes.count()).to_equal(0);
		notes.add(3);
		expect(notes.count()).to_equal(1);
		notes.fill();
		expect(notes.count()).to_equal(12);
	});

	it("union", _ {
		PitchClassSet a;
		PitchClassSet b;
		PitchClassSet c;
		expect(a | b).to_equal(c);
		expect(b | a).to_equal(c);
		a.fill();
		c.fill();
		expect(a | b).to_equal(c);
		expect(b | a).to_equal(c);
		a.clear();
		c.clear();
		a.add(0);
		b.add(7);
		c.add(0);
		c.add(7);
		expect(a | b).to_equal(c);
		expect(b | a).to_equal(c);
		expect(a.count()).to_equal(1);
		expect(b.count()).to_equal(1);
	});

	it("scale size", _ {
		PitchClassSet notes;
		expect(notes.scale_size()).to_equal(1);
		notes.add(0);
		expect(notes.scale_size()).to_equal(1);
		notes.add(3);
		expect(notes.scale_size()).to_equal(2);
	});

	it("clear", _ {
		PitchClassSet notes;
		notes.add(1);
		notes.add(2);
		expect(notes.count()).to_equal(2);
		notes.clear();
		expect(notes.count()).to_equal(0);
	});

	it("highest", _ {
		PitchClassSet notes;
		notes.add(0);
		expect(static_cast<int>(*notes.highest())).to_equal(0);
		notes.add(1);
		expect(static_cast<int>(*notes.highest())).to_equal(1);
		notes.add(7);
		expect(static_cast<int>(*notes.highest())).to_equal(7);
		notes.add(11);
		expect(static_cast<int>(*notes.highest())).to_equal(11);
	});

	it("add untrusted", _ {
		PitchClassSet a;
		a.add_ascending(0);
		a.add_ascending(0);
		a.add_ascending(12);
		expect(static_cast<int>(a.at(0))).to_equal(0);
		expect(static_cast<int>(a.at(1))).to_equal(1);
		expect(static_cast<int>(a.at(2))).to_equal(11);
		expect(a.count()).to_equal(3);
	});

	it("degree of basic", _ {
		PitchClassSet a;
		a.add(0);
		a.add(2);
		a.add(4);
		expect(static_cast<int>(*a.degree_of(0))).to_equal(0);
		expect(static_cast<int>(*a.degree_of(2))).to_equal(1);
		expect(static_cast<int>(*a.degree_of(4))).to_equal(2);
	});

	it("degree of not a scale", _ {
		PitchClassSet a;
		a.add(1);
		a.add(2);
		a.add(4);
		expect(a.degree_of(0).has_value()).to_equal(false);
		expect(static_cast<int>(*a.degree_of(1))).to_equal(0);
		expect(static_cast<int>(*a.degree_of(2))).to_equal(1);
		expect(static_cast<int>(*a.degree_of(4))).to_equal(2);
	});

	it("is subset of", _ {
		PitchClassSet a;
		PitchClassSet b;
		expect(a.is_subset_of(b)).to_be_true();
		expect(b.is_subset_of(a)).to_be_true();
		a.add(3);
		b.add(3);
		expect(a.is_subset_of(b)).to_be_true();
		expect(b.is_subset_of(a)).to_be_true();
		a.add(0);
		expect(a.is_subset_of(b)).to_be_false();
		expect(b.is_subset_of(a)).to_be_true();
		b.add(0);
		b.add(11);
		expect(a.is_subset_of(b)).to_be_true();
		expect(b.is_subset_of(a)).to_be_false();
		a.add(7);
		expect(a.is_subset_of(b)).to_be_false();
		expect(b.is_subset_of(a)).to_be_false();
	});

	it("equality", _ {
		PitchClassSet a;
		PitchClassSet b;
		expect(a).to_equal(b);
		a.add(0);
		expect(a).not_().to_equal(b);
	});

	it("empty note sets compare equal", _ {
		expect(PitchClassSet()).to_equal(PitchClassSet());
	});

	it("is empty", _ {
		PitchClassSet a;
		expect(a.empty()).to_be_true();
		a.add(0);
		expect(a.empty()).to_be_false();
	});

	it("subscript of an empty set is minus one", _ {
		PitchClassSet a;
		for (int i = 0; i < PitchClassSet::kSize; i++) {
			expect(a.nth(i).has_value()).to_equal(false);
		}
	});

	it("subscript keeps the notes in order as notes are added", _ {
		PitchClassSet a;
		a.add(0);
		a.add(2);
		a.add(4);
		a.add(5);
		a.add(7);
		a.add(9);
		a.add(11);
		expect(static_cast<int>(a.at(0))).to_equal(0);
		expect(static_cast<int>(a.at(1))).to_equal(2);
		expect(static_cast<int>(a.at(2))).to_equal(4);
		expect(static_cast<int>(a.at(3))).to_equal(5);
		expect(static_cast<int>(a.at(4))).to_equal(7);
		expect(static_cast<int>(a.at(5))).to_equal(9);
		expect(static_cast<int>(a.at(6))).to_equal(11);
		a.add(1);
		expect(static_cast<int>(a.at(0))).to_equal(0);
		expect(static_cast<int>(a.at(1))).to_equal(1);
		expect(static_cast<int>(a.at(2))).to_equal(2);
		expect(static_cast<int>(a.at(3))).to_equal(4);
		expect(static_cast<int>(a.at(4))).to_equal(5);
		expect(static_cast<int>(a.at(5))).to_equal(7);
		expect(static_cast<int>(a.at(6))).to_equal(9);
		expect(static_cast<int>(a.at(7))).to_equal(11);
	});

	it("subscript gives the notes in order whatever order they were added in", _ {
		PitchClassSet a;
		a.add(0);
		a.add(2);
		a.add(4);
		a.add(5);
		a.add(7);
		a.add(9);
		a.add(11);
		a.add(1);
		expect(static_cast<int>(a.at(0))).to_equal(0);
		expect(static_cast<int>(a.at(1))).to_equal(1);
		expect(static_cast<int>(a.at(2))).to_equal(2);
		expect(static_cast<int>(a.at(3))).to_equal(4);
		expect(static_cast<int>(a.at(4))).to_equal(5);
		expect(static_cast<int>(a.at(5))).to_equal(7);
		expect(static_cast<int>(a.at(6))).to_equal(9);
		expect(static_cast<int>(a.at(7))).to_equal(11);
	});

	it("subscript of a set without the root starts at its lowest note", _ {
		PitchClassSet a;
		a.add(4);
		a.add(7);
		expect(static_cast<int>(a.at(0))).to_equal(4);
		expect(static_cast<int>(a.at(1))).to_equal(7);
	});

	it("remove", _ {
		PitchClassSet a;
		for (int i = 0; i < 12; i++) {
			a.remove(i);
			expect(a.count()).to_equal(0);
		}
		a.fill();
		for (int i = 0; i < 12; i++) {
			expect(a.contains(i)).to_be_true();
			a.remove(i);
			expect(a.contains(i)).to_be_false();
		}
		a.fill();
		for (int i = 11; i >= 0; i--) {
			expect(a.contains(i)).to_be_true();
			a.remove(i);
			expect(a.contains(i)).to_be_false();
		}
	});

	it("get scale", _ {
		expect(built_in_scales().match(deluge::test::preset_steps("major"))).to_equal(std::optional{deluge::test::preset("major")});
		expect(built_in_scales().match(deluge::test::preset_steps("minor"))).to_equal(std::optional{deluge::test::preset("minor")});
		expect(built_in_scales().match(PitchClassSet()).has_value()).to_equal(false);
	});

	it("majorness", _ {
		// Thirds?
		expect(PitchClassSet({0}).majorness()).to_equal(0);
		expect(PitchClassSet({0, 3}).majorness()).to_equal(-1);
		expect(PitchClassSet({0, 4}).majorness()).to_equal(1);
		expect(PitchClassSet({0, 3, 4}).majorness()).to_equal(0);
		// Indeterminate after third, what about 2nd?
		expect(PitchClassSet({0, 1}).majorness()).to_equal(-1);
		expect(PitchClassSet({0, 1, 3, 4}).majorness()).to_equal(-1);
		// Indeterminate after third, what about 6th?
		expect(PitchClassSet({0, 8}).majorness()).to_equal(-1);
		expect(PitchClassSet({0, 8, 3, 4}).majorness()).to_equal(-1);
		// Indeterminate after third, what about 7th?
		expect(PitchClassSet({0, 9}).majorness()).to_equal(1);
		expect(PitchClassSet({0, 9, 3, 4}).majorness()).to_equal(1);
	});

	it("add major dependent mode notes", _ {
		PitchClassSet a;
		// Case 1: the lower interval is present -> preferHigher does not matter
		a.add_major_dependent(1, false, PitchClassSet{1});
		expect(a).to_equal(PitchClassSet({1}));
		a.clear();
		a.add_major_dependent(1, true, PitchClassSet{1});
		expect(a).to_equal(PitchClassSet({1}));

		// Case 2: the higher interval is present -> preferHigher does not matter
		a.clear();
		a.add_major_dependent(1, false, PitchClassSet{2});
		expect(a).to_equal(PitchClassSet({2}));
		a.clear();
		a.add_major_dependent(1, true, PitchClassSet{2});
		expect(a).to_equal(PitchClassSet({2}));

		// Case 3: both intervals are present -> preferHigher does not matter
		a.clear();
		a.add_major_dependent(1, false, PitchClassSet{1, 2});
		expect(a).to_equal(PitchClassSet({1, 2}));
		// Case 3: both intervals are present -> preferHigher does not matter
		a.clear();
		a.add_major_dependent(1, true, PitchClassSet{1, 2});
		expect(a).to_equal(PitchClassSet({1, 2}));

		// Case 4: neither interval is present -> prefer higher determines
		a.clear();
		a.add_major_dependent(1, false, PitchClassSet{});
		expect(a).to_equal(PitchClassSet({1}));
		a.clear();
		a.add_major_dependent(1, true, PitchClassSet{});
		expect(a).to_equal(PitchClassSet({2}));
	});

	it("to implied scale", _ {
		// There's thousands of combinations to test - for sake of making sense what's
		// going on, just going through each semitone on its own.

		// Major scale is the default
		expect(PitchClassSet({}).implied_scale()).to_equal(deluge::test::preset_steps("major"));
		// Minor second gets us the phrygian
		expect(PitchClassSet({1}).implied_scale()).to_equal(deluge::test::preset_steps("phrygian"));
		// Major second gets us the major
		expect(PitchClassSet({2}).implied_scale()).to_equal(deluge::test::preset_steps("major"));
		// Minor third gets us the minor
		expect(PitchClassSet({3}).implied_scale()).to_equal(deluge::test::preset_steps("minor"));
		// Major third gets us the major
		expect(PitchClassSet({4}).implied_scale()).to_equal(deluge::test::preset_steps("major"));
		// Perfect fourth gets us the major
		expect(PitchClassSet({5}).implied_scale()).to_equal(deluge::test::preset_steps("major"));
		// Tritone gets us the lydian scale
		expect(PitchClassSet({6}).implied_scale()).to_equal(deluge::test::preset_steps("lydian"));
		// Perfect fifth gets us the major
		expect(PitchClassSet({7}).implied_scale()).to_equal(deluge::test::preset_steps("major"));
		// Minor sixth gets us the minor
		expect(PitchClassSet({8}).implied_scale()).to_equal(deluge::test::preset_steps("minor"));
		// Major sixth gets us the major
		expect(PitchClassSet({9}).implied_scale()).to_equal(deluge::test::preset_steps("major"));
		// Minor seventh gets us the mixolydian
		expect(PitchClassSet({10}).implied_scale()).to_equal(deluge::test::preset_steps("mixolydian"));
		// Major seventh gets us the major
		expect(PitchClassSet({11}).implied_scale()).to_equal(deluge::test::preset_steps("major"));
	});

	it("highest not in", _ {
		// A is always the receiver and B the argument in these tests.
		PitchClassSet a;
		PitchClassSet b;
		// First the edge cases: empty or full notesets
		//
		//    A     B      result
		//    empty empty  -1
		//    empty full   -1
		//    full  empty  11
		//    full  full   -1
		//
		a.clear();
		b.clear();
		expect(a.highest_not_in(b).has_value()).to_equal(false);
		a.clear();
		b.fill();
		expect(a.highest_not_in(b).has_value()).to_equal(false);
		a.fill();
		b.clear();
		expect(static_cast<int>(*a.highest_not_in(b))).to_equal(11);
		a.fill();
		b.fill();
		expect(a.highest_not_in(b).has_value()).to_equal(false);
		// Major scale in A, one less note in B
		const PitchClassSet major{0, 2, 4, 5, 7, 9, 11};
		a = major;
		for (const uint8_t note : major) {
			b = major;
			b.remove(note);
			expect(static_cast<int>(*a.highest_not_in(b))).to_equal(static_cast<int>(note));
		}
		// Major scale in A, three missing notes in B
		a = major;
		b = major;
		b.remove(4);
		b.remove(7);
		b.remove(11);
		expect(static_cast<int>(*a.highest_not_in(b))).to_equal(11);
	});

	it("modulate by offset", _ {
		PitchClassSet notes = PitchClassSet({0, 1, 4, 11});
		PitchClassSet modulated = notes.rotated(3);
		expect(static_cast<int>(modulated.at(0))).to_equal(2); // wrapped around 11 + 3 % 12 = 2
		expect(static_cast<int>(modulated.at(1))).to_equal(3); // 0 + 3 % 12 = 3
		expect(static_cast<int>(modulated.at(2))).to_equal(4); // 1 + 3 % 12 = 4
		expect(static_cast<int>(modulated.at(3))).to_equal(7); // 4 + 3 % 12 = 7
	});
});

describe musical_key_group("musical key", ${
	it("a default key is C with only the root", _ {
		Key k;
		expect(k.root).to_equal(0);
		expect(k.mode.count()).to_equal(1);
		expect(k.mode.contains(0)).to_be_true();
	});

	it("interval of", _ {
		Key key;
		for (int8_t octave = -10; octave <= 10; octave++) {
			for (uint8_t note = 0; note < 12; note++) {
				for (uint8_t root = 0; root < 12; root++) {
					key.root = root;
					if (root <= note) {
						expect(key.interval_of(note + octave * 12)).to_equal(note - root);
					}
					else {
						// Consider: root B==11, note D=2, offset=3
						expect(key.interval_of(note + octave * 12)).to_equal(12 - root + note);
					}
				}
			}
		}
	});

	it("degree of", _ {
		Key key;
		key.root = 9; // A
		key.mode = deluge::test::preset_steps("minor");

		for (int octave = -2; octave <= 2; octave++) {
			// In key
			expect(key.degree_of(9 + octave * 12)).to_equal(std::optional<uint8_t>{0});  // A
			expect(key.degree_of(11 + octave * 12)).to_equal(std::optional<uint8_t>{1}); // B
			expect(key.degree_of(0 + octave * 12)).to_equal(std::optional<uint8_t>{2});  // C
			expect(key.degree_of(2 + octave * 12)).to_equal(std::optional<uint8_t>{3});  // D
			expect(key.degree_of(4 + octave * 12)).to_equal(std::optional<uint8_t>{4});  // E
			expect(key.degree_of(5 + octave * 12)).to_equal(std::optional<uint8_t>{5});  // F
			expect(key.degree_of(7 + octave * 12)).to_equal(std::optional<uint8_t>{6});  // G
			// Out of key
			expect(key.degree_of(10 + octave * 12)).to_equal(std::optional<uint8_t>{}); // A#
			expect(key.degree_of(1 + octave * 12)).to_equal(std::optional<uint8_t>{});  // C#
			expect(key.degree_of(3 + octave * 12)).to_equal(std::optional<uint8_t>{});  // D#
			expect(key.degree_of(6 + octave * 12)).to_equal(std::optional<uint8_t>{});  // F#
			expect(key.degree_of(8 + octave * 12)).to_equal(std::optional<uint8_t>{});  // G#
		}
	});
});

describe util_group("util", ${
	it("is same note", _ {
		// Exhaustive over a reasonable input range. One expect per check, over the inputs that fail it: CppSpec keeps a
		// result per expect, and this loop checks 160,801 pairs.
		std::vector<std::pair<int, int>> unlikeLegacy1;
		std::vector<std::pair<int, int>> unlikeLegacy2;
		for (int a = -200; a <= 200; a++) {
			for (int b = -200; b <= 200; b++) {
				// Two hand-written same-note checks that same_pitch_class() stands in for.
				int legacy1 = (int32_t)std::abs(a - b) % 12 == 0;
				int legacy2 = (uint16_t)(a - b + 120) % (uint8_t)12 == 0;
				bool same = same_pitch_class(a, b);
				// The first variation matches always.
				if (legacy1 != same) {
					unlikeLegacy1.emplace_back(a, b);
				}
				// The second variation returns bogus values if (a-b+120) goes negative, due to the cast to u16.
				if (a - b + 120 >= 0 && legacy2 != same) {
					unlikeLegacy2.emplace_back(a, b);
				}
			}
		}
		expect(unlikeLegacy1).to_equal(std::vector<std::pair<int, int>>{});
		expect(unlikeLegacy2).to_equal(std::vector<std::pair<int, int>>{});
		// Explicit demo of the legacy2 code misbehaving: both numbers are 2 modulo 12.
		int a = 2;
		int b = 146;
		int legacy2 = (uint16_t)(a - b + 120) % (uint8_t)12 == 0;
		expect(legacy2).to_equal(0);
		expect(same_pitch_class(a, b)).to_be_true();
	});
});

describe scale_mapper_group("scale mapper", ${
	it("smaller target scale exactly used", _ {
		ScaleMapper scaleMapper;
		const PitchClassSet diatonicMajor =   PitchClassSet{0, 2, 4, 5, 7, 9, 11};
		const PitchClassSet pentatonicMajor = PitchClassSet{0, 2, 4,    7, 9};
		PitchClassSet notes = pentatonicMajor;

		std::optional<ScaleChange> changes;
		changes = scaleMapper.change(notes, diatonicMajor, pentatonicMajor);
		expect(changes.has_value()).to_be_true();
		PitchClassSet targetNotes = changes->apply_to(notes);
		// only legal transformation!
		expect(targetNotes).to_equal(pentatonicMajor);

		// Now reverse

		changes = scaleMapper.change(targetNotes, pentatonicMajor, diatonicMajor);
		expect(changes.has_value()).to_be_true();
		PitchClassSet reverseNotes = changes->apply_to(targetNotes);
		expect(reverseNotes).to_equal(notes);
	});

	it("smaller target scale partially used", _ {
		ScaleMapper scaleMapper;
		const PitchClassSet diatonicMajor =   PitchClassSet{0, 2, 4, 5, 7, 9, 11};
		const PitchClassSet pentatonicMajor = PitchClassSet{0, 2, 4,    7, 9};
		const PitchClassSet notes =           PitchClassSet{0,    4,    7};

		std::optional<ScaleChange> changes;
		changes = scaleMapper.change(notes, diatonicMajor, pentatonicMajor);
		expect(changes.has_value()).to_be_true();
		PitchClassSet targetNotes = changes->apply_to(notes);
		// one possible transformation
		expect(targetNotes).to_equal(notes);

		// Now reverse

		changes = scaleMapper.change(targetNotes, pentatonicMajor, diatonicMajor);
		expect(changes.has_value()).to_be_true();
		PitchClassSet reverseNotes = changes->apply_to(targetNotes);
		expect(reverseNotes).to_equal(notes);
	});

	it("notes outside smaller target scale", _ {
		ScaleMapper scaleMapper;
		const PitchClassSet diatonicMajor =   PitchClassSet{0, 2, 4, 5, 7, 9, 11};
		const PitchClassSet pentatonicMajor = PitchClassSet{0, 2, 4,    7, 9};
		const PitchClassSet notes =           PitchClassSet{0,    4,    7, 9, 11};

		std::optional<ScaleChange> changes;
		changes = scaleMapper.change(notes, diatonicMajor, pentatonicMajor);
		expect(changes.has_value()).to_be_true();
		PitchClassSet targetNotes = changes->apply_to(notes);
		// only legal transformation!
		expect(targetNotes).to_equal(pentatonicMajor);

		// Now reverse

		changes = scaleMapper.change(targetNotes, pentatonicMajor, diatonicMajor);
		expect(changes.has_value()).to_be_true();
		PitchClassSet reverseNotes = changes->apply_to(targetNotes);
		expect(reverseNotes).to_equal(notes);
	});

	it("notes don't match target scale plus no root in use", _ {
		// Check that we're not counting root as used if it's not, and still get the right answer
		ScaleMapper scaleMapper;
		const PitchClassSet diatonicMajor =   PitchClassSet{0, 2, 4, 5, 7, 9, 11};
		const PitchClassSet pentatonicMajor = PitchClassSet{0, 2, 4,    7, 9};
		const PitchClassSet notes =           PitchClassSet{   2, 4,    7,    11};
		const PitchClassSet want =            PitchClassSet{   2, 4,    7, 9};

		std::optional<ScaleChange> changes;
		changes = scaleMapper.change(notes, diatonicMajor, pentatonicMajor);
		expect(changes.has_value()).to_be_true();
		PitchClassSet targetNotes = changes->apply_to(notes);
		// the only legal transformation - assuming we don't transpose non-root notes to root.
		expect(targetNotes).to_equal(want);

		// Now reverse

		changes = scaleMapper.change(targetNotes, pentatonicMajor, diatonicMajor);
		expect(changes.has_value()).to_be_true();
		PitchClassSet reverseNotes = changes->apply_to(targetNotes);
		expect(reverseNotes).to_equal(notes);
	});

	it("pentatonic minor to diatonic major", _ {
		ScaleMapper scaleMapper;
		const PitchClassSet pentatonicMinor = PitchClassSet{0, 2, 3,    7, 9};
		const PitchClassSet diatonicMajor =   PitchClassSet{0, 2, 4, 5, 7, 9, 11};
		const PitchClassSet notes =           PitchClassSet{0,    3,    7, 9};
		const PitchClassSet want =            PitchClassSet{0,    4,    7, 9};

		std::optional<ScaleChange> changes;
		changes = scaleMapper.change(notes, pentatonicMinor, diatonicMajor);
		expect(changes.has_value()).to_be_true();
		PitchClassSet targetNotes = changes->apply_to(notes);
		// not the only legal transformation, but certainly the most intuitive one...
		expect(targetNotes).to_equal(want);

		// Now reverse

		changes = scaleMapper.change(targetNotes, diatonicMajor, pentatonicMinor);
		expect(changes.has_value()).to_be_true();
		PitchClassSet reverseNotes = changes->apply_to(targetNotes);
		expect(reverseNotes).to_equal(notes);
	});

	it("chromatic to diatonic major and back stays within the mapper", _ {
		// A 12-note scale is the largest the transition scale store holds: storing it must not write past the mapper.
		GuardedScaleMapper guarded{};
		const PitchClassSet chromatic =     PitchClassSet{0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
		const PitchClassSet diatonicMajor = PitchClassSet{0,    2,    4, 5,    7,    9,     11};
		const PitchClassSet notes =         PitchClassSet{0,    2,    4,       7};

		std::optional<ScaleChange> changes;
		changes = guarded.mapper.change(notes, chromatic, diatonicMajor);
		expect(changes.has_value()).to_be_true();
		PitchClassSet targetNotes = changes->apply_to(notes);
		expect(targetNotes.is_subset_of(diatonicMajor)).to_be_true();

		changes = guarded.mapper.change(targetNotes, diatonicMajor, chromatic);
		expect(changes.has_value()).to_be_true();
		expect(changes->apply_to(targetNotes)).to_equal(notes);
		expect(guarded.after.empty()).to_be_true();
	});

	it("random scale changes map back to the source notes", _ {
		std::random_device r;
		int s1 = r();
		int s2 = r();
		// Output this so it's accessible in case of failure.
		std::cerr << "RANDOM TEST SEEDS = { " << s1 << ", " << s2 << " }" << std::endl;
		std::seed_seq seeds{s1, s2};
		std::mt19937 engine(seeds);

		// random scales in increasing size order (multiple of each size)
		std::vector<PitchClassSet> scales;
		// scaleRange[size] --> index of smallest scale of size or greater
		std::vector<int> scaleRanges;

		scaleRanges.push_back(0); // empty
		scaleRanges.push_back(0); // just the root

		const int nScalesPerSize = 2;

		for (int s = scaleRanges.size(); s < PitchClassSet::kSize; s++) {
			int base = scales.size();
			scaleRanges.push_back(base);
			while (scales.size() - base < nScalesPerSize) {
				PitchClassSet newScale = randomScale(s, engine);
				if (std::find(scales.begin() + base, scales.end(), newScale) == std::end(scales)) {
					scales.push_back(newScale);
				}
			}
		}

		// For each generated scale:
		//   Create a random set of notes in that scale
		//   For each scale of appropriate size for the notes, in random order
		//      Transform the notes to the scale, save the result for the scale.
		//      Transform back to original scale, verify that notes match.
		//      Keep going using transformed notes.

		// Having the same scale mapper for all cases is important: this tests the transition
		// scale flushing logic.
		ScaleMapper scaleMapper;
		for (auto& sourceScale : scales) {
			std::optional<ScaleChange> changes;
			PitchClassSet sourceNotes = randomNotesIn(sourceScale, engine);
			int size = sourceNotes.scale_size();
			int start = scaleRanges[size];
			expect(start).not_().to_be_less_than(0);
			int end = scales.size();
			PitchClassSet testScale = sourceScale;
			PitchClassSet testNotes = sourceNotes;
			for (int n : randomWorklist(start, end, engine)) {
				PitchClassSet targetScale = scales[n];
				changes = scaleMapper.change(testNotes, testScale, targetScale);
				expect(changes.has_value()).to_be_true();
				testNotes = changes->apply_to(testNotes);
				testScale = targetScale;
				expect(testNotes.is_subset_of(testScale)).to_be_true();
				changes = scaleMapper.change(testNotes, testScale, sourceScale);
				expect(changes.has_value()).to_be_true();
				PitchClassSet reverse = changes->apply_to(testNotes);
				expect(reverse).to_equal(sourceNotes);
			}
		}
	});
});

DELUGE_SPEC(music_theory_spec, note_set_group, musical_key_group, util_group, scale_mapper_group)
