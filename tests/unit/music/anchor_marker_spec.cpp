#include "music/anchor_marker.h"

#include <cppspec.hpp>

#include <cstdint>

using namespace deluge::music;

// Ported from main fdfa07dde's tests/unit/accidentals_tests.cpp (AccidentalsTest.selfAndTaggedMarkers' marker checks,
// and AccidentalsTest.markerBytesAreStable). The byte values are the song file's `noteAnchors` encoding.
// clang-format off
describe anchor_marker("the accidental anchor marker", ${
	it("tells self, tagged, plain-offset and derived markers apart", _ {
		expect(AnchorMarker::tagged(1, 0).letter()).to_equal(1);
		expect(AnchorMarker::self().is_tagged()).to_equal(false);
		expect(AnchorMarker::offset(-1).is_tagged()).to_equal(false);
		expect(AnchorMarker::derived().is_tagged()).to_equal(false);
		expect(AnchorMarker::offset(127).is_tagged()).to_equal(false);
		expect(AnchorMarker::self().is_self()).to_equal(true);
		expect(AnchorMarker::self().semitones_to_anchor()).to_equal(0);
		expect(AnchorMarker::offset(-3).semitones_to_anchor()).to_equal(-3);
	});

	it("remembers a tagged marker's letter and distance", _ {
		const AnchorMarker m = AnchorMarker::tagged(5, 1);
		expect(m.is_tagged()).to_equal(true);
		expect(m.is_self()).to_equal(false);
		expect(m.letter()).to_equal(5);
		expect(m.semitones_to_anchor()).to_equal(1);
	});

	it("is derived for a letter outside 0..6", _ {
		expect(AnchorMarker::tagged(7, 0).is_derived()).to_equal(true);
		expect(AnchorMarker::tagged(-1, 0).is_derived()).to_equal(true);
	});

	it("is derived when a tagged distance does not fit, or an offset is 0", _ {
		expect(AnchorMarker::tagged(0, 5).is_derived()).to_equal(true);
		expect(AnchorMarker::tagged(0, -5).is_derived()).to_equal(true);
		expect(AnchorMarker::offset(0).is_derived()).to_equal(true);
	});

	it("round-trips every tagged marker through its byte", _ {
		for (int32_t letter = 0; letter < 7; letter++) {
			for (int32_t o = -AnchorMarker::kMaxTaggedOffset; o <= AnchorMarker::kMaxTaggedOffset; o++) {
				const AnchorMarker tagged = AnchorMarker::tagged(letter, o);
				expect(tagged.is_tagged()).to_equal(true);
				expect(tagged.letter()).to_equal(letter);
				expect(tagged.semitones_to_anchor()).to_equal(o);
				expect(tagged == AnchorMarker::from_byte(tagged.byte())).to_equal(true);
			}
		}
	});

	it("keeps the bytes song files store", _ {
		expect(static_cast<int32_t>(AnchorMarker::derived().byte())).to_equal(0);
		expect(static_cast<int32_t>(AnchorMarker::self().byte())).to_equal(-128);
		expect(static_cast<int32_t>(AnchorMarker::offset(-1).byte())).to_equal(-1);
		expect(static_cast<int32_t>(AnchorMarker::offset(127).byte())).to_equal(127);
		expect(static_cast<int32_t>(AnchorMarker::tagged(0, -4).byte())).to_equal(-127);
		expect(static_cast<int32_t>(AnchorMarker::tagged(6, 4).byte())).to_equal(-65);
		expect(static_cast<int32_t>(AnchorMarker::offset(-64).byte())).to_equal(-64);
		expect(AnchorMarker::offset(-65).is_derived()).to_equal(true); // would collide with the tagged range
	});
});
// clang-format on

CPPSPEC_SPEC(anchor_marker)
