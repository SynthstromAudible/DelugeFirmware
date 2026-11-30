#include "music/chords.h"

#include <cppspec.hpp>

using namespace deluge::music;

// clang-format off
describe chords("music chords: the keyboard's library, its qualities and voicings", ${
	it("names a chord's quality from its degrees, dominant before major", _ {
		expect(chord_quality(NoteSet{{0, 4, 7}}) == ChordQuality::Major).to_equal(true);
		expect(chord_quality(NoteSet{{0, 4, 7, 10}}) == ChordQuality::Dominant).to_equal(true);
		expect(chord_quality(NoteSet{{0, 3, 7}}) == ChordQuality::Minor).to_equal(true);
		expect(chord_quality(NoteSet{{0, 3, 6}}) == ChordQuality::Diminished).to_equal(true);
		expect(chord_quality(NoteSet{{0, 4, 8}}) == ChordQuality::Augmented).to_equal(true);
		expect(chord_quality(NoteSet{{0, 4}}) == ChordQuality::Other).to_equal(true);
	});

	it("lists the library in the keyboard's order, the empty chord first", _ {
		const auto library = chord_library();
		expect(library[0].name.empty()).to_equal(true);
		expect(std::string{library[1].name}).to_equal(std::string{"M"});
		expect(std::string{library[11].name}).to_equal(std::string{"M7"});
		expect(std::string{library[22].name}).to_equal(std::string{"-7\x81" "5\x81" "9"});
		expect(std::string{library[32].name}).to_equal(std::string{"-13"});
		expect(library[1].intervals().has(4)).to_equal(true);
	});

	it("gives each quality ten chords, the empty chord filling the rest", _ {
		expect(std::string{chords_of(ChordQuality::Major)[9].name}).to_equal(std::string{"M13#11"});
		expect(std::string{chords_of(ChordQuality::Dominant)[1].name}).to_equal(std::string{"7"});
		expect(chords_of(ChordQuality::Augmented)[1].name.empty()).to_equal(true);
		expect(std::string{chords_of(ChordQuality::Other)[0].name}).to_equal(std::string{"SUS2"});
	});

	it("steps a chord's voicings, past its last to its last, and keeps a named one's name", _ {
		const Chord& major = chord_library()[1];
		expect(static_cast<int>(chord_voicing(major, 0).offsets[1])).to_equal(4);
		expect(static_cast<int>(chord_voicing(major, 2).offsets[3])).to_equal(-12);
		expect(static_cast<int>(chord_voicing(major, 9).offsets[3])).to_equal(-12);
		const Chord& two = chord_library()[4];
		expect(std::string{chord_voicing(two, 1).name}).to_equal(std::string{"Mu"});
		expect(std::string{chord_voicing(two, 3).name}).to_equal(std::string{"Mu"});
		const Chord& six = chord_library()[3];
		expect(static_cast<int>(chord_voicing(six, 2).offsets[3])).to_equal(9);
	});
});
// clang-format on

CPPSPEC_SPEC(chords)
