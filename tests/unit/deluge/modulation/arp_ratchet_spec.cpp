#include "modulation/arp_ratchet.h"

#include "plugin/types/sync.h"
#include <cstdint>

#include "cppspec.hpp"

using deluge::plugin::SyncLevel;

// clang-format off
describe arp_ratchet("an arp ratchet's doublings at a sync level", ${
	it("are as drawn at the coarser levels", _ {
		for (uint32_t drawn = 0; drawn <= 3; ++drawn) {
			expect(ratchet_doublings(SyncLevel::Sixteenth, drawn)).to_equal(drawn);
			expect(ratchet_doublings(SyncLevel::ThirtySecond, drawn)).to_equal(drawn);
		}
	});
	it("allow at most four notes at 1/64 and two at 1/128", _ {
		expect(ratchet_doublings(SyncLevel::SixtyFourth, 3)).to_equal(2U);
		expect(ratchet_doublings(SyncLevel::SixtyFourth, 1)).to_equal(1U);
		expect(ratchet_doublings(SyncLevel::OneHundredTwentyEighth, 3)).to_equal(1U);
	});
	it("stay none when no ratchet is drawn, at every level", _ {
		expect(ratchet_doublings(SyncLevel::SixtyFourth, 0)).to_equal(0U);
		expect(ratchet_doublings(SyncLevel::OneHundredTwentyEighth, 0)).to_equal(0U);
	});
});
// clang-format on

CPPSPEC_SPEC(arp_ratchet)
