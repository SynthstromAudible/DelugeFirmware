// project::param_notices: the latest param MIDI follow wrote, which the UI shows in its value popup, and the played
// automation of the knobs' or the sound menu's owner, which the UI shows again.
#include "project/owner_key.h"
#include "project/owner_plugin.h"
#include "project/param_address.h"
#include "project/param_notices.h"

#include "project/edit_keep_alive.h"

#include <cstdint>
#include <optional>

#include "cppspec.hpp"
#include "support/spec_main.h"

using deluge::project::FollowedWrite;
using deluge::project::midi_cc_param;
using deluge::project::OwnerId;
using deluge::project::OwnerKey;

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

	describe("the played automation", _ {
		static const OwnerKey knobs{.owner = OwnerId::instrument(2), .clip_id = 7};
		static const OwnerKey menu{.owner = OwnerId::instrument(3), .clip_id = 7};
		static const OwnerKey other{.owner = OwnerId::song(), .clip_id = std::nullopt};
		before_each([] {
			deluge::project::edit_keep_alive().publish(knobs, 7U, std::nullopt, nullptr);
			(void)deluge::project::take_param_automation();
		});
		after_each([] { deluge::project::edit_keep_alive().forget_all(); });

		it("touches the knobs' owner, its mod levels with it unless told not to", _ {
			using namespace deluge::project;
			expect(post_param_automation(knobs, std::nullopt, true)).to_equal(true);
			expect(take_param_automation()).to_equal(uint8_t{kParamNoticeKnobs | kParamNoticeModLevels});
			expect(post_param_automation(knobs, std::nullopt, false)).to_equal(true);
			expect(take_param_automation()).to_equal(uint8_t{kParamNoticeKnobs});
		});

		it("touches the sound menu's owner when it is not the knobs'", _ {
			using namespace deluge::project;
			expect(post_param_automation(menu, menu, true)).to_equal(true);
			expect(take_param_automation()).to_equal(uint8_t{kParamNoticeSoundMenu | kParamNoticeModLevels});
			expect(post_param_automation(knobs, knobs, false)).to_equal(true);
			expect(take_param_automation()).to_equal(uint8_t{kParamNoticeKnobs});
		});

		it("ignores another owner", _ {
			using namespace deluge::project;
			expect(post_param_automation(other, menu, true)).to_equal(false);
			expect(take_param_automation()).to_equal(uint8_t{0});
		});

		it("gathers the posts until a take, which takes them once", _ {
			using namespace deluge::project;
			(void)post_param_automation(knobs, std::nullopt, false);
			(void)post_param_automation(menu, menu, true);
			expect(take_param_automation())
			    .to_equal(uint8_t{kParamNoticeKnobs | kParamNoticeSoundMenu | kParamNoticeModLevels});
			expect(take_param_automation()).to_equal(uint8_t{0});
		});
	});
});
// clang-format on

DELUGE_SPEC(param_notices_spec, param_notices_spec_body)
