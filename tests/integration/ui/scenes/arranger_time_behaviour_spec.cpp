/// @file
/// @brief What the arranger's horizontal turn, X and CROSS SCREEN do: scroll and zoom that stay inside their bounds,
///        time inserted and deleted at the screen's edge as one undo step, the arrangement cleared with X held, and the
///        follow mode that keeps the play cursor on the screen.
///
/// The arranged song (`support/arranger_rig.h`) shows a bar a column and a track a row; its longest track ends at
/// bar 13.

#include "gui/ui/shell_host/arrangement_rows.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"
#include "support/arranger_behaviour.h"
#include "support/arranger_rig.h"
#include "ui/scenes/arranger/arranger_scene.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "ui/shell/profile.h"
#include "ui/widgets/core/input.h"

#include "cppspec.hpp"
#include "support/matchers/value_matchers.h"
#include "support/spec_main.h"

namespace ab = deluge::ui::test::arranger_behaviour;
namespace ar = deluge::ui::test::arranger;
using ab::Hand;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;

namespace {

/// @return The end of the arrangement's longest track, in ticks.
int32_t arrangement_end() {
	int32_t end = 0;
	for (int32_t t = 0; t < currentSong->getNumOutputs(); ++t) {
		for (const ab::Inst& i : ab::insts(t)) {
			end = std::max(end, i.pos + i.length);
		}
	}
	return end;
}

/// @return The play cursor's position, none while the arrangement does not play.
std::optional<int32_t> play_position() {
	return deluge::gui::shell_host::arrangement_rows().play_position();
}

/// @return Every instance of every track, keyed by its id.
std::vector<ab::Inst> all_instances() {
	std::vector<ab::Inst> out;
	for (int32_t t = 0; t < currentSong->getNumOutputs(); ++t) {
		for (const ab::Inst& i : ab::insts(t)) {
			out.push_back(i);
		}
	}
	return out;
}

/// @return The instance with @p id in @p list, none if it is not there.
const ab::Inst* find(const std::vector<ab::Inst>& list, uint32_t id) {
	const auto found = std::ranges::find(list, id, &ab::Inst::id);
	return found == list.end() ? nullptr : &*found;
}

} // namespace

// clang-format off
describe arranger_time_behaviour("scenes/arranger: scroll, zoom, time and follow", $ {

	it("scrolls a column a detent, and never left of the start", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		hand.scroll(1);
		hand.scroll(1);
		expect(ab::x_scroll()).to_equal(2 * ar::bar());
		hand.scroll(-1);
		expect(ab::x_scroll()).to_equal(ar::bar());
		hand.scroll(-5);
		expect(ab::x_scroll()).to_equal(0);
		hand.scroll(-1);
		expect(ab::x_scroll()).to_equal(0);
	});

	it("stops scrolling right just past the arrangement's end, on a column", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		for (int i = 0; i < 6; ++i) {
			hand.scroll(8);
		}
		const int32_t stopped = ab::x_scroll();
		to_be_at_least(expect(stopped), arrangement_end(), "the arrangement's end is reachable");
		to_be_at_most(expect(stopped), arrangement_end() + ab::x_zoom(), "no further than a column past it");
		expect(stopped % ab::x_zoom()).to_equal(0);
		hand.scroll(1);
		expect(ab::x_scroll()).to_equal(stopped);
	});

	it("leaves the arrangement and the undo log alone when it scrolls and zooms", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		const std::string before = ab::arrangement();
		const int32_t depth = ar::undo_depth();
		hand.scroll(3);
		hand.zoom(-1);
		hand.zoom(1);
		hand.scroll(-1);
		expect(ab::arrangement()).to_equal(before);
		expect(ar::undo_depth()).to_equal(depth);
	});

	it("doubles the zoom a detent left and halves it a detent right, and a zoom out and in is a round trip", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		const int32_t bar = ab::x_zoom();
		hand.zoom(1);
		expect(ab::x_zoom()).to_equal(bar / 2);
		hand.zoom(-1);
		expect(ab::x_zoom()).to_equal(bar);
		hand.zoom(-1);
		expect(ab::x_zoom()).to_equal(bar * 2);
		hand.zoom(1);
		expect(ab::x_zoom()).to_equal(bar);
	});

	it("keeps the zoom between three ticks a column and the arrangement's limit, each end sticking", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		for (int i = 0; i < 12; ++i) {
			hand.zoom(1);
		}
		const int32_t in = ab::x_zoom();
		to_be_at_least(expect(in), 3, "no finer than three ticks a column");
		hand.zoom(1);
		expect(ab::x_zoom()).to_equal(in);
		for (int i = 0; i < 16; ++i) {
			hand.zoom(-1);
		}
		const int32_t out = ab::x_zoom();
		to_be_at_least(expect(out), static_cast<int32_t>(deluge::gui::shell_host::arrangement_rows().max_zoom()),
		               "out to the limit");
		hand.zoom(-1);
		expect(ab::x_zoom()).to_equal(out);
		expect(ab::x_scroll() % ab::x_zoom()).to_equal(0);
	});

	it("turns time in on SHIFT: every instance from the screen's left edge on moves a column, in one undo step", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		hand.scroll(1);
		const int32_t edge = ab::x_scroll();
		const std::vector<ab::Inst> before = all_instances();
		const std::string arranged = ab::arrangement();
		const int32_t depth = ar::undo_depth();
		hand.shift_time(1);
		expect(ar::undo_depth() - depth).to_equal(1);
		const std::vector<ab::Inst> after = all_instances();
		expect(after.size()).to_equal(before.size());
		for (const ab::Inst& was : before) {
			const ab::Inst* now = find(after, was.id);
			expect(now).not_().to_equal(static_cast<const ab::Inst*>(nullptr), "the instance is still there");
			expect(now->pos).to_equal(was.pos >= edge ? was.pos + ab::x_zoom() : was.pos);
		}
		const std::string inserted = ab::arrangement();
		hand.undo();
		expect(ab::arrangement()).to_equal(arranged);
		hand.redo();
		expect(ab::arrangement()).to_equal(inserted);
	});

	it("deletes time on SHIFT turned left: every instance after the deleted column moves back, undone in one step", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		hand.scroll(1);
		const int32_t edge = ab::x_scroll();
		const std::vector<ab::Inst> before = all_instances();
		const std::string arranged = ab::arrangement();
		const int32_t depth = ar::undo_depth();
		hand.shift_time(-1);
		expect(ar::undo_depth() - depth).to_equal(1);
		const std::vector<ab::Inst> after = all_instances();
		for (const ab::Inst& was : before) {
			if (was.pos < edge) {
				expect(find(after, was.id)->pos).to_equal(was.pos);
			}
			else if (was.pos >= edge + ab::x_zoom()) {
				const ab::Inst* now = find(after, was.id);
				expect(now).not_().to_equal(static_cast<const ab::Inst*>(nullptr), "the instance is still there");
				expect(now->pos).to_equal(was.pos - ab::x_zoom());
			}
		}
		hand.undo();
		expect(ab::arrangement()).to_equal(arranged);
	});

	it("moves the touched instance's position with time inserted before it, and leaves it with time inserted after", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		auto& arranger = deluge::ui::scenes::arranger::arranger_scene();
		hand.hold(8, 0); // touches the arrangement-only instance at bar 8
		expect(arranger.last_interaction().pos.value_or(-1)).to_equal(8 * ar::bar());
		hand.scroll(2);
		hand.shift_time(1); // a column inserted at bar 2, before it
		expect(arranger.last_interaction().pos.value_or(-1)).to_equal(9 * ar::bar());
		hand.scroll(10);
		hand.shift_time(1); // at bar 12, after it
		expect(arranger.last_interaction().pos.value_or(-1)).to_equal(9 * ar::bar());
	});

	it("leaves an untouched arrangement's last position none when time is inserted", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		hand.shift_time(1);
		expect(deluge::ui::scenes::arranger::arranger_scene().last_interaction().pos.has_value()).to_be_false();
	});

	it("refuses time inserted or deleted while the arrangement plays", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		hand.tap(ButtonId::Play);
		hand.wait(100);
		expect(play_position().has_value()).to_be_true("the arrangement plays");
		const std::string before = ab::arrangement();
		const int32_t depth = ar::undo_depth();
		hand.shift_time(1);
		hand.shift_time(-1);
		expect(ab::arrangement()).to_equal(before);
		expect(ar::undo_depth()).to_equal(depth);
		hand.tap(ButtonId::Play);
	});

	it("refuses time inserted while a track or an instance is held", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		const std::string before = ab::arrangement();
		const int32_t depth = ar::undo_depth();
		hand.down(ab::kAudition, 1);
		hand.shift_time(1);
		hand.up(ab::kAudition, 1);
		hand.down(0, 1, ab::kLongMs);
		hand.shift_time(1);
		hand.up(0, 1);
		expect(ab::arrangement()).to_equal(before);
		expect(ar::undo_depth()).to_equal(depth);
	});

	it("clears the arrangement with X held and BACK, in one step that an undo takes back under the same ids", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		const std::string before = ab::arrangement();
		const int32_t depth = ar::undo_depth();
		hand.press(ButtonId::XEnc);
		hand.tap(ButtonId::Back);
		hand.release(ButtonId::XEnc);
		expect(ar::undo_depth() - depth).to_equal(1);
		expect(all_instances().empty()).to_be_true("no instance left");
		const std::string cleared = ab::arrangement();
		hand.undo();
		expect(ab::arrangement()).to_equal(before);
		hand.redo();
		expect(ab::arrangement()).to_equal(cleared);
	});

	it("does not clear the arrangement with BACK alone, nor with X held while an instance is held", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		const std::string before = ab::arrangement();
		hand.tap(ButtonId::Back); // an undo of nothing
		expect(ab::arrangement()).to_equal(before);
		hand.down(0, 1, ab::kLongMs);
		hand.press(ButtonId::XEnc);
		hand.tap(ButtonId::Back);
		hand.release(ButtonId::XEnc);
		hand.up(0, 1);
		expect(ab::arrangement()).to_equal(before);
	});

	// `origin/main:src/deluge/gui/views/arranger_view.cpp` `ArrangerView::buttonAction` clears from
	// `UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON` exactly, which a record count-in's mode beside it broke.
	it("does not clear the arrangement with X held and BACK during a record count-in", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		const std::string before = ab::arrangement();
		const int32_t saved = playbackHandler.ticksLeftInCountIn;
		playbackHandler.ticksLeftInCountIn = 96;
		hand.press(ButtonId::XEnc);
		hand.tap(ButtonId::Back);
		hand.release(ButtonId::XEnc);
		playbackHandler.ticksLeftInCountIn = saved;
		expect(ab::arrangement()).to_equal(before);
	});

	it("toggles the follow mode on CROSS SCREEN's release, and not when another button was used with it", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		expect(ab::following()).to_be_false();
		hand.tap(ButtonId::CrossScreen);
		expect(ab::following()).to_be_true("on");
		hand.tap(ButtonId::CrossScreen);
		expect(ab::following()).to_be_false("off");
		hand.press(ButtonId::CrossScreen);
		hand.tap(ButtonId::AffectEntire);
		hand.release(ButtonId::CrossScreen);
		expect(ab::following()).to_be_false("the other button used it up");
	});

	it("does not toggle the follow mode while X is held or an instance is", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		hand.press(ButtonId::XEnc);
		hand.tap(ButtonId::CrossScreen);
		hand.release(ButtonId::XEnc);
		expect(ab::following()).to_be_false("X held");
		hand.down(0, 1, ab::kLongMs);
		hand.tap(ButtonId::CrossScreen);
		hand.up(0, 1);
		expect(ab::following()).to_be_false("an instance held");
	});

	it("keeps the play cursor on the screen while following, scrolling the screen along as it plays", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		hand.tap(ButtonId::CrossScreen);
		hand.zoom(1);
		hand.zoom(1); // a quarter bar a column: the screen shows four bars
		const int32_t screen = 16 * ab::x_zoom();
		hand.tap(ButtonId::Play);
		for (int i = 0; i < 6; ++i) {
			hand.wait(2000);
			const std::optional<int32_t> at = play_position();
			if (!at) {
				break;
			}
			to_be_at_least(expect(*at), ab::x_scroll(), "the cursor is not left of the screen");
			expect(*at).to_be_less_than(ab::x_scroll() + screen);
		}
		expect(ab::x_scroll()).to_be_greater_than(0);
		hand.tap(ButtonId::Play);
	});

	it("goes back to where playback began when it ends under a following screen", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		hand.tap(ButtonId::CrossScreen);
		hand.zoom(1);
		hand.zoom(1);
		hand.tap(ButtonId::Play);
		hand.wait(8000);
		expect(ab::x_scroll()).to_be_greater_than(0);
		hand.tap(ButtonId::Play);
		hand.wait(300);
		expect(ab::x_scroll()).to_equal(0);
	});

	it("stops moving the screen when the follow mode is turned off while playing", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		hand.tap(ButtonId::CrossScreen);
		hand.zoom(1);
		hand.zoom(1);
		hand.tap(ButtonId::Play);
		hand.wait(6000);
		hand.tap(ButtonId::CrossScreen);
		expect(ab::following()).to_be_false();
		const int32_t scroll = ab::x_scroll();
		hand.wait(3000);
		expect(ab::x_scroll()).to_equal(scroll);
		hand.tap(ButtonId::Play);
	});

	it("stops following when a scroll by hand leaves the cursor off the screen", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		hand.tap(ButtonId::CrossScreen);
		hand.tap(ButtonId::Play);
		hand.wait(300);
		hand.scroll(3); // three bars on: the cursor, in the first bar, is off to the left
		hand.wait(2000);
		expect(ab::x_scroll()).to_equal(3 * ar::bar());
		hand.tap(ButtonId::Play);
	});
});
// clang-format on

DELUGE_SPEC(arranger_time_behaviour_spec, arranger_time_behaviour)
