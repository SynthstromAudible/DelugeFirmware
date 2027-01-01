// An undo step found by its owner: a recording pass records into its own step while every newer step is a later
// pass's RECORD step; past another gesture's step, once undone, or once wiped, it opens a new step at the front.

#include "app/hosts.h"
#include "base/error.h"
#include "definitions_cxx.hpp"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/action/history.h"
#include "model/action/step_owner.h"
#include "model/channel/recording_changes.h"
#include "model/clip/clip_writes.h"
#include "model/clip/instrument_clip.h"
#include "model/consequence/consequence.h"
#include "model/edits/clip_edits.h"
#include "model/edits/edit.h"
#include "model/edits/recording.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/take_edits.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "playback/playback_handler.h"
#include "playback/recording_pass.h"
#include "ports/session_root.h"
#include "ports/undo_navigation.h"

#include "project/lane_write_scope.h"
#include "project/topology/ids.h"
#include "support/song_fixture.h"

#include <cstddef>
#include <cstdint>

#include "ui/scenes/root_kinds.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

using namespace deluge::ui::scenes;
using deluge::playback::RecordingPass;

namespace {

/// A clean history with a view the root UI, the pass a fresh one.
void fresh() {
	deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
	actionLogger.deleteAllLogs();
	actionLogger.reset_budget_for_test();
	deluge::playback::begin_pass();
}

/// The number of undo steps.
std::size_t undo_steps() {
	std::size_t steps = 0;
	for (const Action* step = actionLogger.firstAction[BEFORE]; step != nullptr; step = step->nextAction) {
		steps++;
	}
	return steps;
}

/// Gives @p step a take record of @p clip, a new mark each time, so no rule takes it for an empty step.
void fill(Action* step, deluge::project::ClipId clip) {
	static uint32_t serial = 0;
	if (step != nullptr && currentSong != nullptr) {
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		deluge::edits::MarkTake mark{{.kind = deluge::project::TakeKind::Overdub, .clip = clip},
		                             deluge::project::TakeMark{.serial = ++serial}};
		(void)deluge::edits::apply(ctx, mark, step);
	}
}

/// Gives @p step a take record of @p clip.
void fill(Action* step, const Clip& clip) {
	fill(step, deluge::project::ClipId{clip.id()});
}

/// @return Whether @p song's take record of @p clip's take is there.
bool take_marked(const Song& song, const Clip& clip) {
	return song.project.takes.contains(
	    deluge::project::TakeKey{.kind = deluge::project::TakeKind::Take, .clip = deluge::project::ClipId{clip.id()}});
}

/// Marks @p clip's take as @p pass's, in @p pass's step.
deluge::Error mark_take(Song& song, const Clip& clip, RecordingPass pass) {
	deluge::edits::Context ctx{song, song.project};
	deluge::edits::MarkTake mark{{.kind = deluge::project::TakeKind::Take, .clip = deluge::project::ClipId{clip.id()}},
	                             deluge::project::TakeMark{.serial = std::to_underlying(pass)}};
	return deluge::edits::apply_in_pass(ctx, mark, pass);
}

/// The step @p pass records into.
Action* step_of(RecordingPass pass) {
	return actionLogger.step_for(ActionType::RECORD, StepOwner{pass});
}

} // namespace

// clang-format off
describe step_owner("an undo step found by its owner", ${
	it("finds a pass's step past a later pass's RECORD step", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		const RecordingPass first = deluge::playback::current_pass();
		Action* const first_step = step_of(first);
		fill(first_step, *f.clip);
		deluge::playback::begin_pass();
		Action* const later_step = step_of(deluge::playback::current_pass());
		fill(later_step, *f.clip);
		expect(later_step).not_().to_equal(first_step);
		expect(step_of(first)).to_equal(first_step);
		expect(actionLogger.firstAction[BEFORE]).to_equal(later_step);
		expect(undo_steps()).to_equal(std::size_t{2});
		fresh();
	});

	it("opens a new step at the front past another gesture's step", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		const RecordingPass pass = deluge::playback::current_pass();
		Action* const take_step = step_of(pass);
		fill(take_step, *f.clip);
		Action* const gesture = actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::NOT_ALLOWED);
		fill(gesture, *f.clip);
		Action* const again = step_of(pass);
		expect(again).not_().to_equal(take_step);
		expect(again).not_().to_equal(gesture);
		expect(actionLogger.firstAction[BEFORE]).to_equal(again);
		expect(undo_steps()).to_equal(std::size_t{3});
		fresh();
	});

	it("opens a new step past another gesture's step, though its own is open behind a later pass's", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		const RecordingPass first = deluge::playback::current_pass();
		Action* const first_step = step_of(first);
		fill(first_step, *f.clip);
		deluge::playback::begin_pass();
		fill(step_of(deluge::playback::current_pass()), *f.clip);
		fill(actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::NOT_ALLOWED), *f.clip);
		Action* const again = step_of(first);
		expect(again).not_().to_equal(first_step);
		expect(actionLogger.firstAction[BEFORE]).to_equal(again);
		expect(undo_steps()).to_equal(std::size_t{4});
		fresh();
	});

	it("opens a new step once its step is undone", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		const RecordingPass pass = deluge::playback::current_pass();
		fill(step_of(pass), *f.clip);
		expect(actionLogger.revert(BEFORE, false, false)).to_equal(true);
		Action* const again = step_of(pass);
		expect(again).not_().to_be_null();
		expect(again->firstConsequence).to_be_null();
		expect(actionLogger.firstAction[AFTER]).to_be_null();
		expect(undo_steps()).to_equal(std::size_t{1});
		fresh();
	});

	it("opens a new step once the history is wiped", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		const RecordingPass pass = deluge::playback::current_pass();
		fill(step_of(pass), *f.clip);
		actionLogger.deleteAllLogs();
		Action* const again = step_of(pass);
		expect(again).not_().to_be_null();
		expect(again->firstConsequence).to_be_null();
		expect(undo_steps()).to_equal(std::size_t{1});
		fresh();
	});

	it("leaves a step that is not the newest its after-state", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		const RecordingPass first = deluge::playback::current_pass();
		Action* const first_step = step_of(first);
		fill(first_step, *f.clip);
		const int32_t scroll_after = deluge::gui::ui::undo_view(*first_step)->clip_x_scroll[AFTER];
		deluge::playback::begin_pass();
		fill(step_of(deluge::playback::current_pass()), *f.clip);
		f.song->persistentView.xScroll[NAVIGATION_CLIP] = scroll_after + 96;
		expect(step_of(first)).to_equal(first_step);
		expect(deluge::gui::ui::undo_view(*first_step)->clip_x_scroll[AFTER]).to_equal(scroll_after);
		f.song->persistentView.xScroll[NAVIGATION_CLIP] = scroll_after;
		fresh();
	});

	it("closes an earlier pass's step once the drain has taken what was noted in it", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		Action* const first_step = step_of(deluge::playback::current_pass());
		fill(first_step, *f.clip);
		deluge::playback::begin_pass();
		fill(step_of(deluge::playback::current_pass()), *f.clip);
		expect(first_step->openForAdditions).to_equal(true); // it may still take what the render noted in its pass
		deluge::channel::record_take(*f.song);
		expect(first_step->openForAdditions).to_equal(false);
		fresh();
	});

	it("leaves no earlier pass's step open as the newest once the later one is undone", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		Action* const first_step = step_of(deluge::playback::current_pass());
		fill(first_step, *f.clip);
		deluge::playback::begin_pass();
		fill(step_of(deluge::playback::current_pass()), *f.clip);
		expect(actionLogger.revert(BEFORE, false, false)).to_equal(true);
		expect(actionLogger.firstAction[BEFORE]).to_equal(first_step);
		expect(first_step->openForAdditions).to_equal(false);
		fresh();
	});

	it("spares an earlier pass's open step, waiting for the drain, when the budget drops the oldest", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		Action* const first_step = step_of(deluge::playback::current_pass());
		fill(first_step, *f.clip);
		deluge::playback::begin_pass();
		fill(step_of(deluge::playback::current_pass()), *f.clip);
		actionLogger.set_budget_for_test(1);
		actionLogger.enforce_budget();
		expect(undo_steps()).to_equal(std::size_t{2});
		expect(actionLogger.firstAction[BEFORE]->nextAction).to_equal(first_step);
		fresh();
	});

	it("spares the current pass's open step when the budget drops the oldest, and drops it closed", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		Action* const take_step = step_of(deluge::playback::current_pass());
		fill(take_step, *f.clip);
		fill(actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::NOT_ALLOWED), *f.clip);
		// Open behind a newer step, as a take's step is once its pass may record behind any step
		take_step->openForAdditions = true;
		actionLogger.set_budget_for_test(1);
		actionLogger.enforce_budget();
		expect(undo_steps()).to_equal(std::size_t{2});
		expect(actionLogger.firstAction[BEFORE]->nextAction).to_equal(take_step);
		take_step->openForAdditions = false;
		actionLogger.enforce_budget();
		expect(undo_steps()).to_equal(std::size_t{1});
		fresh();
	});

	it("commits an older pass's write into its own step behind a newer one", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		const RecordingPass first = deluge::playback::current_pass();
		Action* const first_step = step_of(first);
		fill(first_step, *f.clip);
		deluge::playback::begin_pass();
		fill(step_of(deluge::playback::current_pass()), *f.clip);
		expect(mark_take(*f.song, *f.clip, first)).to_equal(deluge::Error::NONE);
		expect(undo_steps()).to_equal(std::size_t{2});
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true(); // the later pass's step: the mark stays
		expect(take_marked(*f.song, *f.clip)).to_be_true();
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true(); // the first pass's: the mark goes with it
		expect(take_marked(*f.song, *f.clip)).to_be_false();
		fresh();
	});

	it("ends a pass's run where its pass closes", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		const RecordingPass first = deluge::playback::current_pass();
		expect(mark_take(*f.song, *f.clip, first)).to_equal(deluge::Error::NONE);
		expect(deluge::model::pass_runs_open()).to_equal(std::size_t{1});
		deluge::playback::begin_pass();
		deluge::channel::record_take(*f.song);
		expect(deluge::model::pass_runs_open()).to_equal(std::size_t{0});
		fresh();
	});

	it("leaves the budget a pass's step the drain closed until the next step opens, its run ended", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		expect(mark_take(*f.song, *f.clip, deluge::playback::current_pass())).to_equal(deluge::Error::NONE);
		deluge::playback::begin_pass();
		fill(step_of(deluge::playback::current_pass()), *f.clip);
		actionLogger.set_budget_for_test(1);
		deluge::channel::record_take(*f.song);
		expect(deluge::model::pass_runs_open()).to_equal(std::size_t{0});
		expect(undo_steps()).to_equal(std::size_t{2}); // as after any drain: the budget drops it at the next opening
		fresh();
	});

	it("lets go of every pass's run when the history is wiped", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		expect(mark_take(*f.song, *f.clip, deluge::playback::current_pass())).to_equal(deluge::Error::NONE);
		expect(deluge::model::pass_runs_open()).to_equal(std::size_t{1});
		actionLogger.deleteAllLogs();
		expect(deluge::model::pass_runs_open()).to_equal(std::size_t{0});
		fresh();
	});

	it("writes a pass's mark unrecorded while the arrangement records, opening no step", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		const RecordingMode recording = playbackHandler.recording;
		playbackHandler.recording = RecordingMode::ARRANGEMENT; // no undo while the arrangement records
		expect(mark_take(*f.song, *f.clip, deluge::playback::current_pass())).to_equal(deluge::Error::NONE);
		playbackHandler.recording = recording;
		expect(take_marked(*f.song, *f.clip)).to_be_true();
		expect(undo_steps()).to_equal(std::size_t{0});
		fresh();
	});

	it("drops a take's step when its abort leaves only its take record", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		expect(mark_take(*f.song, *f.clip, deluge::playback::current_pass())).to_equal(deluge::Error::NONE);
		expect(undo_steps()).to_equal(std::size_t{1});
		actionLogger.drop_step_of_start_only(deluge::project::ClipId{f.clip->id()});
		expect(undo_steps()).to_equal(std::size_t{0});
		expect(take_marked(*f.song, *f.clip)).to_be_false(); // the mark it wrote goes with it
		fresh();
	});

	it("undoes an older take of a clip after a newer take's step was dropped", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		const RecordingPass first = deluge::playback::current_pass();
		expect(mark_take(*f.song, *f.clip, first)).to_equal(deluge::Error::NONE);
		fill(step_of(first), *f.clip); // more than its take: the abort leaves it
		deluge::playback::begin_pass();
		expect(mark_take(*f.song, *f.clip, deluge::playback::current_pass())).to_equal(deluge::Error::NONE);
		expect(undo_steps()).to_equal(std::size_t{2});
		actionLogger.drop_step_of_start_only(deluge::project::ClipId{f.clip->id()});
		expect(undo_steps()).to_equal(std::size_t{1});
		expect(take_marked(*f.song, *f.clip)).to_be_true(); // the older take's mark, back
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(take_marked(*f.song, *f.clip)).to_be_false();
		fresh();
	});

	it("ends the redo when a pass records behind an undo, as next does", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		const RecordingPass first = deluge::playback::current_pass();
		fill(step_of(first), *f.clip);
		deluge::playback::begin_pass();
		fill(step_of(deluge::playback::current_pass()), *f.clip);
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(actionLogger.firstAction[AFTER]).not_().to_be_null();
		expect(mark_take(*f.song, *f.clip, first)).to_equal(deluge::Error::NONE);
		expect(actionLogger.firstAction[AFTER]).to_be_null(); // a change recorded ends what there was to redo
		expect(actionLogger.revert(AFTER, false, false)).to_be_false();
		expect(undo_steps()).to_equal(std::size_t{2}); // the undo closed its step: the write opens one of its own
		fresh();
	});

	it("ends the redo when a pass claims a made clip's listing behind an undo, as next does", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		const RecordingPass first = deluge::playback::current_pass();
		fill(step_of(first), *f.clip);
		deluge::playback::begin_pass();
		fill(step_of(deluge::playback::current_pass()), *f.clip);
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(actionLogger.firstAction[AFTER]).not_().to_be_null();
		// A clip the render made, handed in unrecorded, and its listing claimed by its take's pass, as the hand-in does
		deluge::edits::Context ctx{*f.song, f.song->project};
		deluge::edits::AddClip add{deluge::project::TrackId{f.instrument->id().value_or(0)},
		                           deluge::model::ClipList::Session, 1, deluge::project::ClipId{f.clip->id()}};
		const bool added = [&] {
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Edit}; // as the drain's hand-in
		const deluge::edits::RecordNothing recording{f.song->project};
			return add.apply(ctx).has_value();
		}();
		expect(added).to_be_true();
		if (add.id()) {
			deluge::edits::ClaimListing listing{*add.id()};
			expect(deluge::edits::apply_in_pass(ctx, listing, first)).to_equal(deluge::Error::NONE);
		}
		expect(actionLogger.firstAction[AFTER]).to_be_null();
		expect(undo_steps()).to_equal(std::size_t{2});
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true(); // the claim's step takes the clip out
		if (add.id()) {
			expect(f.song->clipForId(std::to_underlying(*add.id()))).to_be_null();
		}
		fresh();
	});

	it("drops an aborted take's start-only step that is not the newest", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		Action* const aborted = step_of(deluge::playback::current_pass());
		expect(mark_take(*f.song, *f.clip, deluge::playback::current_pass())).to_equal(deluge::Error::NONE);
		deluge::playback::begin_pass();
		Action* const later = step_of(deluge::playback::current_pass());
		fill(later, deluge::project::ClipId{f.clip->id() + 1});
		expect(later->empty()).to_be_false();
		actionLogger.drop_step_of_start_only(deluge::project::ClipId{f.clip->id()});
		expect(undo_steps()).to_equal(std::size_t{1});
		expect(actionLogger.firstAction[BEFORE]).to_equal(later);
		fresh();
	});
});
// clang-format on

DELUGE_SPEC(step_owner_spec, step_owner)
