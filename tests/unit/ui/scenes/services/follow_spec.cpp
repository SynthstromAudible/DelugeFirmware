#include "ui/scenes/services/follow.h"

#include "cppspec.hpp"

#include "support/spec_main.h"

using deluge::ui::scenes::bind::ArrangementNavigation;
using deluge::ui::scenes::services::Follow;

namespace {

constexpr int32_t kZoom = 48; // ticks per square: not a power of two, so no shift stands in for the division

ArrangementNavigation at(int32_t x_scroll) {
	return {.x_scroll = x_scroll, .x_zoom = static_cast<uint32_t>(kZoom), .y_scroll = 0};
}

} // namespace

// clang-format off
describe follow_service("services::Follow", $ {
	it("follows only with the mode on and the cursor on the screen", _ {
		Follow f;
		f.reassess(false, 5 * kZoom, at(0));
		expect(f.following()).to_be_false();
		f.reassess(true, std::nullopt, at(0));
		expect(f.following()).to_be_false();
		f.reassess(true, 20 * kZoom, at(0)); // right of the screen
		expect(f.following()).to_be_false();
		f.reassess(true, 5 * kZoom + 7, at(0));
		expect(f.following()).to_be_true();
		expect(f.squares_behind()).to_equal(5);
	});

	it("keeps the cursor its squares behind, one square at a time", _ {
		Follow f;
		f.reassess(true, 5 * kZoom, at(0));
		expect(f.scroll_for(5 * kZoom + 10, at(0)).has_value()).to_be_false();
		const auto s = f.scroll_for(6 * kZoom, at(0));
		expect(s.has_value()).to_be_true();
		expect(s.value_or(-1)).to_equal(kZoom);
	});

	it("never scrolls left of 0, measuring the squares behind again there", _ {
		Follow f;
		f.reassess(true, 5 * kZoom, at(0)); // 5 squares behind
		const auto s = f.scroll_for(1 * kZoom, at(4 * kZoom));
		expect(s.has_value()).to_be_true();
		expect(s.value_or(-1)).to_equal(0);
		expect(f.squares_behind()).to_equal(1);
	});

	it("returns at playback's end to the cursor's starting screen, not to a far start scroll (QA1)", _ {
		Follow f;
		f.playback_started(0);
		f.reassess(true, 24 * kZoom, at(20 * kZoom)); // 4 squares behind
		// ((20 * kZoom + kZoom / 2) / kZoom - 4) * kZoom: legacy's formula; its always-true "near" test made it 0.
		expect(f.scroll_at_end(20 * kZoom, at(30 * kZoom))).to_equal(16 * kZoom);
	});

	it("snaps back to the start scroll when the end lands within its bound of it", _ {
		Follow f;
		f.playback_started(16 * kZoom + 2); // kZoom >> 4 is 3 ticks
		f.reassess(true, 20 * kZoom, at(16 * kZoom));
		expect(f.scroll_at_end(20 * kZoom, at(30 * kZoom))).to_equal(16 * kZoom + 2);
	});
});
// clang-format on

DELUGE_SPEC(follow_spec, follow_service)
