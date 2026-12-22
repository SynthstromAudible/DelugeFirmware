/// @file
/// @brief What the arranger's status and audition pads and its vertical turn do to the tracks: mute, solo and arm, the
///        hold of a track and what it is handed to, the row scroll's bounds, tracks moved, typed and deleted, each edit
///        one undo step that undo and redo carry back and forth.
///
/// The arranged song (`support/arranger_rig.h`): tracks 0 synth, 1 kit, 2 MIDI, 3 CV, 4 and 5 audio, each holding a
/// session clip; the arrangement shows a track a row from the first.

#include "gui/ui/ui.h"
#include "model/clip/instrument_clip.h"
#include "model/instrument/kit.h"
#include "model/song/clip_iterators.h"
#include "model/song/song.h"
#include "project/lane_write_scope.h"
#include "support/arranger_behaviour.h"
#include "support/arranger_rig.h"
#include "support/outcome_capture.h"
#include "support/popup_capture.h"
#include "support/preset_card.h"
#include "ui/scenes/arranger/arranger_scene.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <vector>

#include "ui/shell/profile.h"
#include "ui/widgets/core/input.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace ab = deluge::ui::test::arranger_behaviour;
namespace ar = deluge::ui::test::arranger;
using ab::Hand;
using ab::kAudition;
using ab::kStatus;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;

namespace {

/// @brief The presets a new track or a type change reads, written once.
void write_presets_once() {
	static bool written = false;
	if (!written) {
		deluge::ui::scenes::spec::write_load_presets();
		written = true;
	}
}

Output& track_at(int32_t index) {
	return *currentSong->getOutputFromIndex(index);
}

/// @return The tracks' kinds in the song's order, one letter each.
std::string kinds() {
	std::string out;
	for (int32_t i = 0; i < currentSong->getNumOutputs(); ++i) {
		out += ar::kind_letter(track_at(i));
	}
	return out;
}

const deluge::ui::scenes::arranger::ArrangerScene& scene() {
	return deluge::ui::scenes::arranger::arranger_scene();
}

} // namespace

// clang-format off
describe arranger_tracks_behaviour("scenes/arranger: tracks", $ {
	write_presets_once();

	it("mutes a track on its status pad and unmutes it on the next press, and no other track", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		hand.tap(kStatus, 2);
		expect(track_at(2).mutedInArrangementMode).to_be_true("muted");
		for (const int32_t other : {0, 1, 3, 4, 5}) {
			expect(track_at(other).mutedInArrangementMode).to_be_false("only the pressed row");
		}
		hand.tap(kStatus, 2);
		expect(track_at(2).mutedInArrangementMode).to_be_false("unmuted");
	});

	it("moves the master transpose interval, not the key, with SHIFT and Y_ENC held while the vertical encoder turns", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		const int32_t root = currentSong->project.scale.key.root;
		const int32_t interval = currentSong->masterTransposeInterval;
		hand.press(ButtonId::Shift);
		hand.press(ButtonId::YEnc);
		hand.rows(1);
		hand.release(ButtonId::YEnc);
		hand.release(ButtonId::Shift);
		expect(currentSong->masterTransposeInterval).to_equal(interval + 1);
		expect(static_cast<int32_t>(currentSong->project.scale.key.root)).to_equal(root);
	});

	it("leaves the master transpose interval alone with Y_ENC held and no SHIFT", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		const int32_t interval = currentSong->masterTransposeInterval;
		hand.press(ButtonId::YEnc);
		hand.rows(1);
		hand.release(ButtonId::YEnc);
		expect(currentSong->masterTransposeInterval).to_equal(interval);
	});

	it("says why the arranger transposed nothing when no clip is in a scale", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		for (InstrumentClip* clip : InstrumentClips::everywhere(currentSong)) {
			{
				const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
				clip->set_in_scale_mode(false);
			}
		}
		deluge::ui::scenes::spec::PopupCapture popups;
		hand.press(ButtonId::YEnc);
		hand.rows(1);
		hand.release(ButtonId::YEnc);
		uitest::present_outcomes();
		expect(popups.last_popup()).to_equal(std::string{"Can't Transpose: No Scale Mode Clips"});
	});

	it("does nothing on a status pad past the last track", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		const std::string before = ar::model_digest();
		hand.tap(kStatus, 7);
		expect(ar::model_digest()).to_equal(before);
	});

	it("mutes a track on its status pad while another track's audition pad is held", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		hand.down(kAudition, 0);
		hand.tap(kStatus, 1);
		hand.up(kAudition, 0);
		expect(track_at(1).mutedInArrangementMode).to_be_true();
	});

	it("solos a track on its status pad with X held, and unsolos it the same way", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		hand.press(ButtonId::XEnc);
		hand.tap(kStatus, 0);
		hand.release(ButtonId::XEnc);
		expect(track_at(0).soloingInArrangementMode).to_be_true("soloing");
		expect(track_at(0).mutedInArrangementMode).to_be_false("soloing is not muting");
		expect(track_at(1).soloingInArrangementMode).to_be_false();
		hand.press(ButtonId::XEnc);
		hand.tap(kStatus, 0);
		hand.release(ButtonId::XEnc);
		expect(track_at(0).soloingInArrangementMode).to_be_false("not soloing");
	});

	it("arms the tracks whose status pads are pressed while RECORD's arming view is up, and mutes again after it", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		hand.press(ButtonId::Record, 1300);
		hand.tap(kStatus, 3);
		hand.tap(kStatus, 4);
		hand.tap(kStatus, 4);
		hand.release(ButtonId::Record);
		hand.wait(1000);
		expect(track_at(3).armedForRecording).to_be_true("armed");
		expect(track_at(4).armedForRecording).to_be_false("armed and disarmed");
		expect(track_at(3).mutedInArrangementMode).to_be_false("the pads armed, not muted");
		hand.tap(kStatus, 3);
		expect(track_at(3).mutedInArrangementMode).to_be_true("the view is over: the pad mutes");
	});

	it("holds a track while its audition pad is down and ends the hold, and its audition, when it is let go", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		auto& kit = static_cast<Kit&>(track_at(1));
		hand.down(kAudition, 1);
		expect(scene().held_track().has_value()).to_be_true("held");
		expect(std::to_underlying(scene().held_track()->track)).to_equal(std::to_underlying(ar::track(1)));
		expect(kit.isAnyAuditioningHappening()).to_be_true("auditioning");
		hand.up(kAudition, 1);
		expect(scene().held_track().has_value()).to_be_false("let go");
		expect(kit.isAnyAuditioningHappening()).to_be_false("silent");
		expect(static_cast<int>(currentUIMode)).to_equal(static_cast<int>(UI_MODE_NONE));
	});

	it("hands the hold to a second audition pad, whose release then ends it, and the first pad's does not", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		hand.down(kAudition, 0);
		hand.down(kAudition, 1);
		expect(std::to_underlying(scene().held_track()->track)).to_equal(std::to_underlying(ar::track(1)));
		hand.up(kAudition, 0);
		expect(scene().held_track().has_value()).to_be_true("the second pad's hold stays");
		hand.up(kAudition, 1);
		expect(scene().held_track().has_value()).to_be_false();
	});

	it("begins no hold from an audition pad pressed with X held", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		hand.press(ButtonId::XEnc);
		hand.down(kAudition, 1);
		expect(scene().held_track().has_value()).to_be_false();
		hand.up(kAudition, 1);
		hand.release(ButtonId::XEnc);
	});

	it("scrolls the rows a detent, from the last track at the top to the first track at the bottom, no further", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		const int32_t count = currentSong->getNumOutputs();
		hand.rows(1);
		expect(ab::y_scroll()).to_equal(1);
		for (int i = 0; i < 12; ++i) {
			hand.rows(1);
		}
		expect(ab::y_scroll()).to_equal(count - 1);
		for (int i = 0; i < 20; ++i) {
			hand.rows(-1);
		}
		expect(ab::y_scroll()).to_equal(-7);
		hand.rows(-1);
		expect(ab::y_scroll()).to_equal(-7);
	});

	it("leaves the arrangement and the undo log alone when the rows scroll", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		const std::string before = ab::arrangement();
		const int32_t depth = ar::undo_depth();
		hand.rows(2);
		hand.rows(-4);
		expect(ab::arrangement()).to_equal(before);
		expect(ar::undo_depth()).to_equal(depth);
	});

	it("moves a held track a place on a vertical turn, the rows with it, and undo and redo put both back and forth", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		const std::vector<uint32_t> order = ab::track_order();
		const int32_t depth = ar::undo_depth();
		hand.down(kAudition, 2);
		hand.rows(1);
		hand.up(kAudition, 2);
		expect(ar::undo_depth() - depth).to_equal(1);
		std::vector<uint32_t> moved = order;
		std::swap(moved[2], moved[3]); // the third track went down a place
		expect(ab::track_order()).to_equal(moved);
		expect(ab::y_scroll()).to_equal(1);
		hand.undo();
		expect(ab::track_order()).to_equal(order);
		expect(ab::y_scroll()).to_equal(0);
		hand.redo();
		expect(ab::track_order()).to_equal(moved);
		expect(ab::y_scroll()).to_equal(1);
	});

	it("moves a held track back up the order on a turn left", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		const std::vector<uint32_t> order = ab::track_order();
		hand.down(kAudition, 3);
		hand.rows(-1);
		hand.up(kAudition, 3);
		std::vector<uint32_t> moved = order;
		std::swap(moved[2], moved[3]);
		expect(ab::track_order()).to_equal(moved);
		expect(ab::y_scroll()).to_equal(-1);
	});

	it("does not move the last track further down, nor the first further up", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		const std::vector<uint32_t> order = ab::track_order();
		const int32_t depth = ar::undo_depth();
		hand.down(kAudition, 5);
		hand.rows(1);
		hand.up(kAudition, 5);
		hand.down(kAudition, 0);
		hand.rows(-1);
		hand.up(kAudition, 0);
		expect(ab::track_order()).to_equal(order);
		expect(ar::undo_depth()).to_equal(depth);
	});

	it("moves a track no further than the turn's detents, and all of them in one undo step", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		const std::vector<uint32_t> order = ab::track_order();
		const int32_t depth = ar::undo_depth();
		hand.down(kAudition, 1);
		hand.rows(3);
		hand.up(kAudition, 1);
		expect(ar::undo_depth() - depth).to_equal(1);
		std::vector<uint32_t> moved = order;
		std::rotate(moved.begin() + 1, moved.begin() + 2, moved.begin() + 5); // the kit went three places down
		expect(ab::track_order()).to_equal(moved);
		hand.undo();
		expect(ab::track_order()).to_equal(order);
	});

	it("leaves a track's own type alone when its type's button is pressed, and with SHIFT or with an audio track", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		const std::string before = kinds();
		const int32_t depth = ar::undo_depth();
		hand.down(kAudition, 2);
		hand.tap(ButtonId::Midi); // the same type
		hand.press(ButtonId::Shift);
		hand.tap(ButtonId::Cv);
		hand.release(ButtonId::Shift);
		hand.up(kAudition, 2);
		hand.down(kAudition, 4);
		hand.tap(ButtonId::Synth); // an audio track takes no type
		hand.up(kAudition, 4);
		expect(kinds()).to_equal(before);
		expect(ar::undo_depth()).to_equal(depth);
	});

	it("refuses a kit for a synth that holds notes", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		const std::string before = kinds();
		hand.down(kAudition, 0);
		hand.tap(ButtonId::Kit);
		hand.up(kAudition, 0);
		expect(kinds()).to_equal(before);
	});

	it("turns a held MIDI track into a CV track in its place, and the hold goes on with the CV track", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		hand.down(kAudition, 2);
		hand.tap(ButtonId::Cv);
		expect(kinds()).to_equal(std::string{"skccaa"});
		expect(scene().held_track().has_value()).to_be_true("still held");
		expect(std::to_underlying(scene().held_track()->track)).to_equal(std::to_underlying(ar::track(2)));
		hand.up(kAudition, 2);
		expect(scene().held_track().has_value()).to_be_false();
		expect(static_cast<int>(currentUIMode)).to_equal(static_cast<int>(UI_MODE_NONE));
	});

	it("turns a held CV track into an audio track on SELECT's press, in its place", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		hand.down(kAudition, 3);
		hand.tap(ButtonId::SelectEnc);
		hand.up(kAudition, 3);
		expect(kinds()).to_equal(std::string{"skmaaa"});
	});

	it("leaves a synth with notes a synth on SELECT's press", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		hand.down(kAudition, 0);
		hand.tap(ButtonId::SelectEnc);
		hand.up(kAudition, 0);
		expect(kinds()).to_equal(std::string{"skmcaa"});
	});

	it("refuses to delete a track that holds clips, with SAVE and its audition pad held", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		const std::vector<uint32_t> order = ab::track_order();
		hand.down(kAudition, 2);
		hand.tap(ButtonId::Save);
		hand.up(kAudition, 2);
		expect(ab::track_order()).to_equal(order);
	});

	it("makes a new track from an empty row's audition pad, holds it, and an undo takes it away", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.settle = true;
		side.enter();
		Hand hand{side};
		const std::vector<uint32_t> order = ab::track_order();
		const int32_t depth = ar::undo_depth();
		hand.down(kAudition, 6, 400); // the row below the last track
		expect(currentSong->getNumOutputs()).to_equal(static_cast<int32_t>(order.size()) + 1);
		expect(ar::undo_depth() - depth).to_equal(1);
		expect(scene().held_track().has_value()).to_be_true("the new track is held while its pad is down");
		hand.up(kAudition, 6);
		expect(scene().held_track().has_value()).to_be_false();
		hand.undo();
		hand.wait(400);
		expect(ab::track_order()).to_equal(order);
	});

	it("deletes a new track, which holds no clips, with SAVE while it is held, and an undo brings it back", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.settle = true;
		side.enter();
		Hand hand{side};
		hand.down(kAudition, 6, 400);
		const std::vector<uint32_t> with_new = ab::track_order();
		hand.tap(ButtonId::Save);
		hand.up(kAudition, 6);
		expect(currentSong->getNumOutputs()).to_equal(static_cast<int32_t>(with_new.size()) - 1);
		expect(scene().held_track().has_value()).to_be_false();
		hand.undo();
		hand.wait(400);
		expect(ab::track_order()).to_equal(with_new);
	});
});
// clang-format on

DELUGE_SPEC(arranger_tracks_behaviour_spec, arranger_tracks_behaviour)
