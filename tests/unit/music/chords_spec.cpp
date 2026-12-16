#include "music/western/chords.h"

#include <cstdint>
#include <optional>

#include <cppspec.hpp>

using namespace deluge::music;
using namespace deluge::music::western;

// clang-format off
describe chords("music chords: the keyboard's library, its qualities and voicings", ${
	it("names a chord's quality from its degrees, dominant before major", _ {
		expect(chord_quality(PitchClassSet{{0, 4, 7}})).to_equal(ChordQuality::Major);
		expect(chord_quality(PitchClassSet{{0, 4, 7, 10}})).to_equal(ChordQuality::Dominant);
		expect(chord_quality(PitchClassSet{{0, 3, 7}})).to_equal(ChordQuality::Minor);
		expect(chord_quality(PitchClassSet{{0, 3, 6}})).to_equal(ChordQuality::Diminished);
		expect(chord_quality(PitchClassSet{{0, 4, 8}})).to_equal(ChordQuality::Augmented);
		expect(chord_quality(PitchClassSet{{0, 4}})).to_equal(ChordQuality::Other);
	});

	it("lists the library in the keyboard's order, the empty chord first", _ {
		const auto library = chord_library();
		expect(library[0].name.empty()).to_equal(true);
		expect(std::string{library[1].name}).to_equal(std::string{"M"});
		expect(std::string{library[11].name}).to_equal(std::string{"M7"});
		expect(std::string{library[22].name}).to_equal(std::string{"-7\x81" "5\x81" "9"});
		expect(std::string{library[32].name}).to_equal(std::string{"-13"});
		expect(library[1].intervals().contains(4)).to_equal(true);
	});

	it("gives each quality ten chords, the empty chord filling the rest", _ {
		expect(std::string{chords_of(ChordQuality::Major)[9].name}).to_equal(std::string{"M13#11"});
		expect(std::string{chords_of(ChordQuality::Dominant)[1].name}).to_equal(std::string{"7"});
		expect(chords_of(ChordQuality::Augmented)[1].name.empty()).to_equal(true);
		expect(std::string{chords_of(ChordQuality::Other)[0].name}).to_equal(std::string{"SUS2"});
	});

	it("steps a chord's voicings, past its last to its last, and keeps a named one's name", _ {
		const Chord& major = chord_library()[1];
		expect(chord_voicing(major, 0).offsets[1]).to_equal(std::optional<int8_t>{4});
		expect(chord_voicing(major, 0).offsets[3]).to_equal(std::optional<int8_t>{}); // plays no note
		expect(chord_voicing(major, 2).offsets[3]).to_equal(std::optional<int8_t>{-12});
		expect(chord_voicing(major, 9).offsets[3]).to_equal(std::optional<int8_t>{-12});
		const Chord& two = chord_library()[4];
		expect(std::string{chord_voicing(two, 1).name}).to_equal(std::string{"Mu"});
		expect(std::string{chord_voicing(two, 3).name}).to_equal(std::string{"Mu"});
		const Chord& six = chord_library()[3];
		expect(chord_voicing(six, 2).offsets[3]).to_equal(std::optional<int8_t>{9});
	});
});
// clang-format on

CPPSPEC_SPEC(chords)
