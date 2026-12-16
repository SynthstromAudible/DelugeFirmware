// project::param_notices: the latest param MIDI follow wrote, which the UI shows in its value popup.
#include "project/param_notices.h"

#include <optional>

#include "support/spec_main.h"

using deluge::project::FollowedWrite;
using deluge::project::midi_cc_param;

namespace {

FollowedWrite write_of(int32_t cc, int32_t knob_pos) {
	return FollowedWrite{.param = midi_cc_param(cc), .knob_pos = knob_pos};
}

} // namespace

// clang-format off
describe param_notices_spec_body("project::param_notices", ${
	it("hands over the latest write once", _ {
		deluge::project::post_followed_write(write_of(1, 10));
		deluge::project::post_followed_write(write_of(2, -20));
		const std::optional<FollowedWrite> taken = deluge::project::take_followed_write();
		expect(taken.has_value()).to_equal(true);
		if (taken) {
			expect(taken->param).to_equal(midi_cc_param(2));
			expect(taken->knob_pos).to_equal(-20);
		}
		expect(deluge::project::take_followed_write().has_value()).to_equal(false);
	});

	it("has nothing to hand over before a write", _ {
		(void)deluge::project::take_followed_write();
		expect(deluge::project::take_followed_write().has_value()).to_equal(false);
	});
});
// clang-format on

DELUGE_SPEC(param_notices_spec, param_notices_spec_body)
