/// @file
/// @brief What the arranger's main pads do to the arrangement: instances made, held, resized, dragged, cloned, cycled
///        through their track's clips and deleted, each edit one undo step that undo and redo carry back and forth.
///
/// The arranged song (`support/arranger_rig.h`) shows a bar a column and a track a row: the synth (row 0) holds a
/// two-loop instance of its first session clip at bar 0, an arrangement-only instance at bar 8 and an empty one at
/// bar 12; the kit (row 1) and the second audio track (row 4) hold one instance at bar 0; the MIDI and CV tracks (rows
/// 2 and 3) hold none.

#include "gui/ui/root_ui.h"
#include "model/clip/clip.h"
#include "model/song/song.h"
#include "support/arranger_behaviour.h"
#include "support/arranger_rig.h"
#include "support/root_view_is.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <string>
#include <vector>

#include "ui/scenes/root_kinds.h"
#include "ui/shell/profile.h"
#include "ui/widgets/core/input.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace ab = deluge::ui::test::arranger_behaviour;
namespace ar = deluge::ui::test::arranger;
using ab::Hand;
using ab::kStatus;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;

namespace {

/// @brief The arrangement after @p edit, then after one undo and one redo of it: the edit made one undo step, undo
///        brought the arrangement back and redo carried it forward to the same.
struct Roundtrip {
	std::string before;
	std::string after;
	std::string undone;
	std::string redone;
	int32_t steps = 0;
};

/// @brief Runs @p edit on @p hand, then undoes and redoes it, recording the arrangement at each point.
template <typename F>
Roundtrip round_trip(Hand& hand, F&& edit) {
	Roundtrip r;
	r.before = ab::arrangement();
	const int32_t depth = ar::undo_depth();
	edit();
	r.after = ab::arrangement();
	r.steps = ar::undo_depth() - depth;
	hand.undo();
	r.undone = ab::arrangement();
	hand.redo();
	r.redone = ab::arrangement();
	return r;
}

} // namespace

// clang-format off
describe arranger_instances_behaviour("scenes/arranger: instances", $ {

		it("takes the clip of the instance last touched when made after it on its own track, and is one undo step", _ {
			ar::Rig rig;
			ar::ShimSide side{rig};
			side.enter();
			Hand hand{side};
			const auto first = ab::insts(0).front();
			hand.hold(1, 0); // touches the synth's first instance, which plays its first session clip
			const size_t count = ab::insts(0).size();
			const Roundtrip r = round_trip(hand, [&] { hand.tap(5, 0); });
			expect(r.steps).to_equal(1);
			expect(r.undone).to_equal(r.before);
			expect(r.redone).to_equal(r.after);
			// The undo and redo above left it made again.
			const auto made = ab::insts(0);
			expect(made.size()).to_equal(count + 1);
			const auto it_made = ab::at_pos(made, 5 * ar::bar());
			expect(it_made.has_value()).to_be_true("an instance at bar 5");
			expect(it_made->clip_id).to_equal(first.clip_id);
			expect(it_made->session_clip).to_be_true();
			expect(it_made->length).to_equal(static_cast<int32_t>(
			    currentSong->live.clips.session_clips[0]->loopLength()));
		});

		it("takes the clip of the touched instance's section when made on another track", _ {
			ar::Rig rig;
			ar::ShimSide side{rig};
			side.enter();
			Hand hand{side};
			// The kit's instance is touched, its clip in section 0: the synth's new instance plays its section-0 clip,
			// not the one it holds in section 1.
			hand.hold(0, 1);
			const auto synth_section_0 = ab::insts(0).front().clip_id;
			hand.tap(5, 0);
			const auto made = ab::insts(0);
			const auto at5 = ab::at_pos(made, 5 * ar::bar());
			expect(at5.has_value()).to_be_true("an instance at bar 5");
			expect(at5->clip_id).to_equal(synth_section_0);
		});

		it("takes the track's section-0 session clip when no instance was touched yet", _ {
			ar::Rig rig;
			ar::ShimSide side{rig};
			side.enter();
			Hand hand{side};
			hand.tap(2, 2); // the MIDI track holds no instance, and no instance was touched: section 0
			const auto made = ab::insts(2);
			expect(made.size()).to_equal(size_t{1});
			expect(made[0].pos).to_equal(2 * ar::bar());
			expect(made[0].session_clip).to_be_true("the section-0 clip: no section was touched yet");
			expect(made[0].length).to_equal(static_cast<int32_t>(
			    currentSong->getOutputFromIndex(2)->getActiveClip()->loopLength()));
		});

		it("is made empty after an arrangement-only instance was touched, and gets a clip of its own as its pad is let "
		   "go", _ {
			ar::Rig rig;
			ar::ShimSide side{rig};
			side.enter();
			Hand hand{side};
			const auto white = ab::insts(0)[1];
			hand.hold(8, 0); // the arrangement-only instance at bar 8: no section to take a clip from
			hand.tap(4, 0);
			const auto made = ab::insts(0);
			const auto at4 = ab::at_pos(made, 4 * ar::bar());
			expect(at4.has_value()).to_be_true("an instance at bar 4");
			expect(at4->has_clip).to_be_true("given a clip");
			expect(at4->session_clip).to_be_false("an arrangement-only clip, its own");
			expect(at4->clip_id).not_().to_equal(white.clip_id);
		});

		it("is not made on an empty row below the tracks", _ {
			ar::Rig rig;
			ar::ShimSide side{rig};
			side.enter();
			Hand hand{side};
			const std::string before = ab::arrangement();
			const int32_t depth = ar::undo_depth();
			hand.tap(2, 7);
			expect(ab::arrangement()).to_equal(before);
			expect(ar::undo_depth()).to_equal(depth);
		});

		it("is lengthened to the end of a second pad's column, and let go without being deleted", _ {
			ar::Rig rig;
			ar::ShimSide side{rig};
			side.enter();
			Hand hand{side};
			const Roundtrip r = round_trip(hand, [&] {
				hand.down(0, 1);
				hand.tap(3, 1);
				hand.up(0, 1);
			});
			expect(r.steps).to_equal(1);
			expect(ab::insts(1).size()).to_equal(size_t{1});
			expect(r.undone).to_equal(r.before);
			expect(r.redone).to_equal(r.after);
			expect(ab::insts(1).front().length).to_equal(4 * ar::bar());
		});

		it("is shortened to end where a second pad's column starts", _ {
			ar::Rig rig;
			ar::ShimSide side{rig};
			side.enter();
			Hand hand{side};
			const Roundtrip r = round_trip(hand, [&] {
				hand.down(0, 0);
				hand.tap(1, 0);
				hand.up(0, 0);
			});
			expect(r.steps).to_equal(1);
			expect(r.undone).to_equal(r.before);
			expect(r.redone).to_equal(r.after);
			expect(ab::insts(0).front().length).to_equal(ar::bar());
		});

		it("is lengthened no further than the next instance on its track", _ {
			ar::Rig rig;
			ar::ShimSide side{rig};
			side.enter();
			Hand hand{side};
			hand.down(0, 0);
			hand.tap(10, 0); // past the arrangement-only instance at bar 8
			hand.up(0, 0);
			expect(ab::insts(0).front().length).to_equal(8 * ar::bar());
			expect(ab::insts(0).size()).to_equal(size_t{3});
		});

		it("ignores a second pad left of it, and the other pads of its release", _ {
			ar::Rig rig;
			ar::ShimSide side{rig};
			side.enter();
			Hand hand{side};
			const std::string before = ab::arrangement();
			const int32_t depth = ar::undo_depth();
			hand.down(1, 0);
			hand.tap(0, 0);
			hand.up(1, 0);
			// Its release came after a second pad was pressed, so it is no tap: nothing is deleted or entered.
			expect(ab::arrangement()).to_equal(before);
			expect(ar::undo_depth()).to_equal(depth);
		});

		it("deleted by a tap on its head, and back under its id by an undo", _ {
			ar::Rig rig;
			ar::ShimSide side{rig};
			side.enter();
			Hand hand{side};
			const auto kit = ab::insts(1).front();
			const Roundtrip r = round_trip(hand, [&] { hand.tap(0, 1); });
			expect(r.steps).to_equal(1);
			expect(ab::contains(r.after, std::format("i{}@", kit.id))).to_be_false("gone");
			expect(r.undone).to_equal(r.before);
			expect(r.redone).to_equal(r.after);
		});

		it("deletes an arrangement-only instance and the clip it alone played, and an undo brings both back", _ {
			ar::Rig rig;
			ar::ShimSide side{rig};
			side.enter();
			Hand hand{side};
			const std::string before = ab::arrangement();
			expect(ab::contains(ar::model_digest(), " | aonly | x=")).to_be_false("one such clip");
			hand.tap(8, 0);
			expect(ab::insts(0).size()).to_equal(size_t{2});
			expect(ab::contains(ar::model_digest(), " | aonly | x=")).to_be_true("the clip went with it");
			hand.undo();
			expect(ab::arrangement()).to_equal(before);
			expect(ab::contains(ar::model_digest(), " | aonly | x=")).to_be_false("the clip is back");
		});

		it("deleted by a tap on an empty instance, which is given its clip first, and undone step by step", _ {
			ar::Rig rig;
			ar::ShimSide side{rig};
			side.enter();
			Hand hand{side};
			const std::string before = ab::arrangement();
			const int32_t depth = ar::undo_depth();
			hand.tap(12, 0);
			expect(ab::insts(0).size()).to_equal(size_t{2});
			const int32_t steps = ar::undo_depth() - depth;
			expect(steps).to_be_greater_than(0);
			for (int32_t i = 0; i < steps; ++i) {
				hand.undo();
			}
			expect(ab::arrangement()).to_equal(before);
		});

		it("is not deleted by a press held past a tap", _ {
			ar::Rig rig;
			ar::ShimSide side{rig};
			side.enter();
			Hand hand{side};
			const std::string before = ab::arrangement();
			hand.hold(0, 1);
			expect(ab::arrangement()).to_equal(before);
		});

		it("enters its session clip by a tap on its body", _ {
			ar::Rig rig;
			ar::ShimSide side{rig};
			side.enter();
			Hand hand{side};
			const auto synth = ab::insts(0).front();
			hand.tap(1, 0);
			hand.wait(400);
			expect(deluge::ui::scenes::spec::app_root_kind()).not_().to_equal(std::optional{deluge::ui::scenes::root_kind::kArranger});
			expect(currentSong->getCurrentClip()->id()).to_equal(synth.clip_id);
		});

		it("becomes arrangement-only under SHIFT, one undo step, a clone of its clip's content", _ {
			ar::Rig rig;
			ar::ShimSide side{rig};
			side.enter();
			Hand hand{side};
			const auto kit = ab::insts(1).front();
			const Roundtrip r = round_trip(hand, [&] {
				hand.press(ButtonId::Shift);
				hand.tap(0, 1);
				hand.release(ButtonId::Shift);
			});
			expect(r.steps).to_equal(1);
			const auto now = ab::insts(1);
			expect(now.size()).to_equal(size_t{1});
			expect(now[0].session_clip).to_be_false("its own clip now");
			expect(now[0].pos).to_equal(kit.pos);
			expect(now[0].length).to_equal(kit.length);
			expect(now[0].clip_id).not_().to_equal(kit.clip_id);
			expect(r.undone).to_equal(r.before);
			expect(r.redone).to_equal(r.after);
		});

		it("is left as it was by SHIFT on an arrangement-only instance, an empty one, and empty time", _ {
			ar::Rig rig;
			ar::ShimSide side{rig};
			side.enter();
			Hand hand{side};
			const std::string before = ab::arrangement();
			const int32_t depth = ar::undo_depth();
			hand.press(ButtonId::Shift);
			hand.tap(8, 0);
			hand.tap(12, 0);
			hand.tap(5, 2);
			hand.release(ButtonId::Shift);
			expect(ab::arrangement()).to_equal(before);
			expect(ar::undo_depth()).to_equal(depth);
		});

		it("steps through its track's session clips and off the end to an empty instance, and back", _ {
			ar::Rig rig;
			ar::ShimSide side{rig};
			side.enter();
			Hand hand{side};
			const auto first = ab::insts(0).front();
			hand.down(0, 0, 100);
			const auto clip_now = [] { return ab::insts(0).front(); };
			hand.turn(EncoderRole::Select, 1);
			const auto second = clip_now();
			expect(second.has_clip).to_be_true("a clip");
			expect(second.session_clip).to_be_true("a session clip");
			expect(second.clip_id).not_().to_equal(first.clip_id);
			hand.turn(EncoderRole::Select, 1);
			expect(clip_now().has_clip).to_be_false("past the last clip: empty");
			hand.turn(EncoderRole::Select, -1);
			expect(clip_now().clip_id).to_equal(second.clip_id);
			hand.turn(EncoderRole::Select, -1);
			expect(clip_now().clip_id).to_equal(first.clip_id);
			hand.up(0, 0);
			// The held instance is let go with its clip, still on the track, and nothing deleted it.
			expect(ab::insts(0).size()).to_equal(size_t{3});
		});

		it("leaves an arrangement-only instance's clip alone", _ {
			ar::Rig rig;
			ar::ShimSide side{rig};
			side.enter();
			Hand hand{side};
			const std::string before = ab::arrangement();
			hand.down(8, 0, 100);
			hand.turn(EncoderRole::Select, 1);
			hand.up(8, 0);
			expect(ab::arrangement()).to_equal(before);
		});

		it("moves with the screen as the horizontal turn scrolls, in one undo step", _ {
			ar::Rig rig;
			ar::ShimSide side{rig};
			side.enter();
			Hand hand{side};
			const auto kit = ab::insts(1).front();
			const Roundtrip r = round_trip(hand, [&] {
				hand.down(0, 1, 100);
				hand.scroll(2);
				hand.up(0, 1);
			});
			expect(r.steps).to_equal(1);
			expect(r.undone).to_equal(r.before);
			expect(r.redone).to_equal(r.after);
			const auto moved = ab::insts(1);
			expect(moved.size()).to_equal(size_t{1});
			expect(moved[0].id).to_equal(kit.id);
			expect(moved[0].pos).to_equal(2 * ar::bar());
			expect(moved[0].length).to_equal(kit.length);
		});

		it("stays where it last sat validly when dragged onto the next instance, and the drag edits nothing", _ {
			ar::Rig rig;
			ar::ShimSide side{rig};
			side.enter();
			Hand hand{side};
			const std::string before = ab::arrangement();
			const int32_t depth = ar::undo_depth();
			hand.down(0, 0, 100);
			hand.scroll(7); // its two squares would reach into the instance at bar 8
			hand.wait(300);
			hand.up(0, 0);
			expect(ab::arrangement()).to_equal(before);
			expect(ar::undo_depth()).to_equal(depth);
		});

		it("is dropped on the first valid place past the instance in its way", _ {
			ar::Rig rig;
			ar::ShimSide side{rig};
			side.enter();
			Hand hand{side};
			const auto synth = ab::insts(0);
			// The first instance is two bars long; the arrangement-only one at bar 8 is one bar, the empty one at bar 12
			// one bar: bar 9 is the first place the first instance fits past them.
			expect(synth[0].length).to_equal(2 * ar::bar());
			expect(synth[1].pos + synth[1].length).to_equal(9 * ar::bar());
			hand.down(0, 0, 100);
			hand.scroll(7); // into the one at bar 8: refused
			expect(ab::insts(0)[0].pos).to_equal(0);
			hand.scroll(2);
			hand.up(0, 0);
			const auto moved = ab::insts(0);
			expect(moved.size()).to_equal(size_t{3});
			const auto it_moved = ab::with_id(moved, synth[0].id);
			expect(it_moved.has_value()).to_be_true("the same instance");
			expect(it_moved->length).to_equal(synth[0].length);
			expect(it_moved->pos).to_equal(9 * ar::bar());
		});

		it("is held at the start by a turn left: neither it nor the screen goes before 0", _ {
			ar::Rig rig;
			ar::ShimSide side{rig};
			side.enter();
			Hand hand{side};
			const std::string before = ab::arrangement();
			hand.down(0, 1, 100);
			hand.scroll(-1);
			hand.scroll(-1);
			hand.up(0, 1);
			expect(ab::x_scroll()).to_equal(0);
			expect(ab::arrangement()).to_equal(before);
		});

		it("keeps its track and the rows' scroll under vertical turns", _ {
			ar::Rig rig;
			ar::ShimSide side{rig};
			side.enter();
			Hand hand{side};
			const std::string before = ab::arrangement();
			const int32_t y = ab::y_scroll();
			hand.down(0, 1, ab::kLongMs);
			hand.rows(1);
			hand.rows(-1);
			hand.up(0, 1);
			expect(ab::arrangement()).to_equal(before);
			expect(ab::y_scroll()).to_equal(y);
		});

		it("moves an arrangement-only instance's clip into the session on SESSION, and the session opens", _ {
			ar::Rig rig;
			ar::ShimSide side{rig};
			side.enter();
			Hand hand{side};
			const size_t clips = currentSong->live.clips.session_clips.size();
			hand.down(8, 0);
			hand.tap(ButtonId::Session);
			expect(currentSong->live.clips.session_clips.size()).to_equal(clips + 1);
			hand.up(8, 0);
		});

		it("refuses SESSION with an empty instance held: the arranger stays and the session gains no clip", _ {
			ar::Rig rig;
			ar::ShimSide side{rig};
			side.enter();
			Hand hand{side};
			const size_t clips = currentSong->live.clips.session_clips.size();
			hand.down(12, 0);
			hand.tap(ButtonId::Session);
			expect(currentSong->live.clips.session_clips.size()).to_equal(clips);
			expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kArranger});
			hand.up(12, 0);
		});

		it("refuses SAVE's track delete with an instance held while its track holds clips", _ {
			ar::Rig rig;
			ar::ShimSide side{rig};
			side.enter();
			Hand hand{side};
			const std::string before = ab::arrangement();
			const int32_t tracks = currentSong->getNumOutputs();
			hand.down(0, 1, ab::kLongMs);
			hand.tap(ButtonId::Save);
			hand.up(0, 1);
			expect(currentSong->getNumOutputs()).to_equal(tracks);
			expect(ab::arrangement()).to_equal(before);
		});
});
// clang-format on

DELUGE_SPEC(arranger_instances_behaviour_spec, arranger_instances_behaviour)
