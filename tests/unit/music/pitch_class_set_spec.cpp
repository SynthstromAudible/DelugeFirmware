

#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <vector>

import deluge.music.core;

#include "support/matchers/contract_matchers.h"
#include <cppspec.hpp>

using deluge::test::matchers::calling;

using namespace deluge::music;

namespace {

/// @brief The value of a lookup as an int, or -100 when it has none, so a miss and a hit compare in one expectation.
int value_or_miss(std::optional<uint8_t> v) {
	return v ? static_cast<int>(*v) : -100;
}

} // namespace

// clang-format off
describe pitch_class_set("PitchClassSet and the octave helpers", ${
	it("has no nth class past its count", _ {
		const PitchClassSet set{0, 4, 7};
		expect(value_or_miss(set.nth(3))).to_equal(-100);
		expect(value_or_miss(set.nth(1))).to_equal(4);
	});

	it("reads a known degree with at, and violates past the count", _ {
		const PitchClassSet set{0, 4, 7};
		expect(static_cast<int>(set.at(2))).to_equal(7);
		to_violate_contract(expect(calling([&] { (void)set.at(3); })), "PC02");
	});

	it("violates on a class outside the octave", _ {
		PitchClassSet set;
		to_violate_contract(expect(calling([&] { set.add(12); })), "PC01");
	});

	it("has no degree for an absent class", _ {
		const PitchClassSet set{0, 4, 7};
		expect(value_or_miss(set.degree_of(5))).to_equal(-100);
		expect(value_or_miss(set.degree_of(7))).to_equal(2);
	});

	it("has no highest class when empty", _ {
		expect(value_or_miss(PitchClassSet{}.highest())).to_equal(-100);
		expect(value_or_miss(PitchClassSet{0, 9}.highest())).to_equal(9);
	});

	it("has no highest class outside a set that covers it", _ {
		const PitchClassSet set{0, 4, 7};
		expect(value_or_miss(set.highest_not_in(PitchClassSet{0, 4, 7, 9}))).to_equal(-100);
		expect(value_or_miss(set.highest_not_in(PitchClassSet{7}))).to_equal(4);
	});

	it("iterates its classes ascending", _ {
		std::vector<int> seen;
		for (const uint8_t pc : PitchClassSet{7, 0, 4}) {
			seen.push_back(pc);
		}
		expect(seen).to_equal(std::vector<int>{0, 4, 7});
	});

	it("adds ascending with today's rule", _ {
		PitchClassSet set;
		set.add_ascending(0);
		set.add_ascending(4);
		set.add_ascending(2);
		expect(set.bits()).to_equal(PitchClassSet{0, 4, 5}.bits());
		set.add_ascending(20);
		expect(set.bits()).to_equal(PitchClassSet{0, 4, 5, 11}.bits());
	});

	it("masks bits to the octave", _ {
		expect(static_cast<int>(PitchClassSet::from_bits(0xF001).bits())).to_equal(0x001);
	});

	it("rotates without changing itself", _ {
		const PitchClassSet set{0, 4, 7};
		expect(set.rotated(5).bits()).to_equal(PitchClassSet{5, 9, 0}.bits());
		expect(set.bits()).to_equal(PitchClassSet{0, 4, 7}.bits());
	});

	it("floors pitch classes and octaves of negative notes", _ {
		expect(static_cast<int>(pitch_class(-1))).to_equal(11);
		expect(octave_of(-1)).to_equal(-1);
		expect(octave_of(std::numeric_limits<int32_t>::min())).to_equal(-178956971);
		expect(octave_of(std::numeric_limits<int32_t>::max())).to_equal(178956970);
		expect(note_from(-1, 11)).to_equal(-1);
		expect(shift_octaves(5, -2)).to_equal(-19);
		expect(same_pitch_class(2, 14)).to_equal(true);
		expect(same_pitch_class(2, 13)).to_equal(false);
		expect(static_cast<int>(kStepsPerOctave)).to_equal(12);
	});
});
// clang-format on

CPPSPEC_SPEC(pitch_class_set)
