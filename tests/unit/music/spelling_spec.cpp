#include "music/key.h"
#include "music/pitch_class_set.h"
#include "music/scales.h"
#include "music/western/spelling.h"
#include "support/scale_presets.h"

#include <cstdint>

#include <cppspec.hpp>

using namespace deluge::music;
using namespace deluge::music::western;

namespace {

Key key_of(int16_t root, PitchClassSet notes) {
	Key key;
	key.root = root;
	key.mode = notes;
	return key;
}

bool flats(int16_t root, PitchClassSet notes) {
	return prefers_flats(key_of(root, notes));
}

} // namespace

// Ported from main fdfa07dde's tests/unit/scale_tests.cpp (MusicalKeyTest.prefersFlats, .accidentalAnchor).
// clang-format off
describe spelling("key-based spelling", ${
	it("spells keys whose relative major is F, Bb, Eb, Ab or Db with flats, and every other key with sharps", _ {
		expect(flats(0, deluge::test::preset_steps("major"))).to_equal(false);      // C major
		expect(flats(5, deluge::test::preset_steps("major"))).to_equal(true);       // F major
		expect(flats(10, deluge::test::preset_steps("major"))).to_equal(true);      // Bb major
		expect(flats(7, deluge::test::preset_steps("major"))).to_equal(false);      // G major
		expect(flats(2, deluge::test::preset_steps("minor"))).to_equal(true);       // D minor
		expect(flats(9, deluge::test::preset_steps("minor"))).to_equal(false);      // A minor
		expect(flats(4, deluge::test::preset_steps("minor"))).to_equal(false);      // E minor
		expect(flats(0, deluge::test::preset_steps("minor"))).to_equal(true);       // C minor
		expect(flats(2, deluge::test::preset_steps("dorian"))).to_equal(false);     // D dorian (parent C)
		expect(flats(7, deluge::test::preset_steps("mixolydian"))).to_equal(false); // G mixolydian (parent C)
		expect(flats(6, deluge::test::preset_steps("major"))).to_equal(false);      // F# major
		expect(flats(1, deluge::test::preset_steps("major"))).to_equal(true);       // Db major
		expect(flats(10, PitchClassSet({0, 3, 5, 7, 10}))).to_equal(true);          // Bb pentatonic minor (parent Db)
		expect(flats(0, PitchClassSet({0, 2, 3, 5, 7, 8, 11}))).to_equal(true);     // C harmonic minor
	});

	it("reads a root outside 0..11 by its pitch class", _ {
		expect(flats(-7, deluge::test::preset_steps("major"))).to_equal(true);
		expect(flats(65, deluge::test::preset_steps("major"))).to_equal(true);
	});

	it("tells whether a note of any octave is in the key", _ {
		const Key c_major = key_of(0, deluge::test::preset_steps("major"));
		expect(is_in_key(c_major, 64)).to_equal(true);
		expect(is_in_key(c_major, 64 - 36)).to_equal(true);
		expect(is_in_key(c_major, 61)).to_equal(false);
		expect(is_in_key(c_major, -1)).to_equal(true); // B
	});

	it("anchors an out-of-key note on the in-key note below it with sharps, above it with flats", _ {
		Key key = key_of(0, deluge::test::preset_steps("major"));
		expect(accidental_anchor(key, 61, Spelling::Sharps)).to_equal(60);
		expect(accidental_anchor(key, 61, Spelling::Flats)).to_equal(62);
		expect(accidental_anchor(key, 70, Spelling::Flats)).to_equal(71);
		expect(accidental_anchor(key, 71, Spelling::Flats)).to_equal(71);
		expect(accidental_anchor(key, 71, Spelling::Sharps)).to_equal(71);

		key.mode = PitchClassSet({0, 3, 5, 7, 10}); // C pentatonic minor
		expect(accidental_anchor(key, 61, Spelling::Sharps)).to_equal(60);
		expect(accidental_anchor(key, 62, Spelling::Sharps)).to_equal(60);
		expect(accidental_anchor(key, 61, Spelling::Flats)).to_equal(63);
		expect(accidental_anchor(key, 71, Spelling::Flats)).to_equal(72);
	});

	it("spells a SpelledKey once and anchors through it", _ {
		const SpelledKey f_major{key_of(5, deluge::test::preset_steps("major"))};
		expect(f_major.spelling == Spelling::Flats).to_equal(true);
		expect(f_major.display_anchor(61)).to_equal(62); // Db on the D row
		expect(f_major.display_anchor(62)).to_equal(62);
		const SpelledKey g_major{key_of(7, deluge::test::preset_steps("major"))};
		expect(g_major.spelling == Spelling::Sharps).to_equal(true);
		expect(g_major.display_anchor(61)).to_equal(60); // C# on the C row
	});
});
// clang-format on

CPPSPEC_SPEC(spelling)
