// Each clip's place is a record of its own (project::ClipPlaces): the runtime lists follow the places by difference at
// the end of the operation that wrote or restored them, a load adopts the lists unnoted, and the code that still
// changes the runtime lists itself records the change into the step that is open.

#include "app/hosts.h"
#include "definitions_cxx.hpp"
#include "model/action/action_logger.h"
#include "model/action/step_label.h"
#include "model/channel/instance_copy.h"
#include "model/clip/clip_array.h"
#include "model/clip/clip_reconciler.h"
#include "model/clip/clip_writes.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/unlisted_clips.h"
#include "model/edits/clip_edits.h"
#include "model/edits/commit.h"
#include "model/edits/edit.h"
#include "model/edits/instance_edits.h"
#include "model/edits/record_pairs.h"
#include "model/edits/recording.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/session_macro_edits.h"
#include "model/edits/track_edits.h"
#include "model/edits/write_recorder.h"
#include "model/model_stack.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "project/arrangement.h"
#include "project/capture_stores.h"
#include "project/captured_versions.h"
#include "project/lane_write_scope.h"
#include "project/topology/ids.h"
#include "project/unrecorded.h"
#include "ui/scenes/root_kinds.h"

#include "support/song_fixture.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.project.clip_places;
import deluge.project.transaction;

using namespace deluge::ui::scenes;
using deluge::edits::AddClip;
using deluge::edits::Context;
using deluge::model::StepLabel;
using deluge::project::ClipId;
using deluge::project::ClipPlaceRecords;
using deluge::project::SessionMacroKind;
using deluge::project::TrackId;

namespace {

std::vector<uint32_t> ids_of(const ClipArray& array) {
	std::vector<uint32_t> ids;
	for (const Clip* clip : array) {
		ids.push_back(clip->id());
	}
	return ids;
}

std::vector<uint32_t> ids_of(std::span<const ClipId> list) {
	std::vector<uint32_t> ids;
	for (const ClipId id : list) {
		ids.push_back(std::to_underlying(id));
	}
	return ids;
}

/// The kind of session macro @p slot in @p song.
SessionMacroKind macro_kind(const Song& song, std::size_t slot) {
	return song.project.session_macros.get()->slots[slot].kind;
}

TrackId track_of(const spec::SongFixture& f) {
	return TrackId{f.instrument->id().value_or(0)};
}

/// Adds a clone of @p f's clip to the session list at @p index, as an Edit does with no step; @return the clone.
Clip* add_clone(spec::SongFixture& f, int32_t index) {
	Context ctx{*f.song, f.song->project};
	const deluge::project::LaneWriteScope seed1{deluge::project::LaneWrite::Fresh}; // the spec's seed
	AddClip add{track_of(f), deluge::model::ClipList::Session, index, ClipId{f.clip->id()}};
	(void)add.apply(ctx);
	return f.song->live.clips.session_clips[index];
}

} // namespace

// clang-format off
describe clip_place_records("clip place records", ${
	it("lists a clip by its place record", _ {
		spec::SongFixture f = spec::make_synth_song();
		Clip* clone = add_clone(f, 0);
		expect(ids_of(f.song->project.clip_places.session())).to_equal(ids_of(f.song->live.clips.session_clips));
		expect(ids_of(f.song->live.clips.session_clips).front()).to_equal(clone->id());
	});

	it("stops and keeps unlisted a clip whose place a restore erases", _ {
		spec::SongFixture f = spec::make_synth_song();
		Clip* clone = add_clone(f, 1);
		const ClipId id{clone->id()};
		clone->activeIfNoSolo = true;
		spec::seed_session_macro(*f.song, 3,
		                         {.kind = deluge::project::SessionMacroKind::CLIP_LAUNCH, .clip_id = clone->id()});
		deluge::project::CapturedVersions pairs;
		pairs.of<ClipPlaceRecords>().push_back(
		    {.key = id, .before = {}, .after = f.song->project.clip_places.version(id)});
		deluge::edits::RecordPairs undo_of{std::move(pairs)};
		Context ctx{*f.song, f.song->project};
		// Held as a step would hold it: its pairs make the clip's place again, so it keeps the clip
		std::expected<deluge::edits::Inverse, Error> redo = std::unexpected(Error::BUG);
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Undo};
			redo = undo_of.apply(ctx);
		}
		expect(redo.has_value()).to_be_true();
		expect(ids_of(f.song->live.clips.session_clips)).to_equal(std::vector<uint32_t>{f.clip->id()});
		expect(f.song->live.unlisted_clips.holds(id)).to_be_true();
		expect(clone->activeIfNoSolo).to_be_false();
		const std::optional<deluge::model::ClipLaunch> launch = f.song->live.unlisted_clips.launch_at_removal(id);
		expect(launch.has_value()).to_be_true();
		expect(launch.value_or(deluge::model::ClipLaunch{}).active_if_no_solo).to_be_true();
		expect(launch.value_or(deluge::model::ClipLaunch{}).launch_macros).to_equal(uint8_t{1U << 3U});
	});

	it("a load leaves no step and nothing for the clips stage", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ClipId clone{add_clone(f, 1)->id()};
		actionLogger.deleteAllLogs();
		deluge::model::clip_writes::adopt_all(*f.song);
		expect(actionLogger.firstAction[BEFORE]).to_be_null();
		// No clip kept aside, and none a step retains
		expect(std::pair{f.song->live.unlisted_clips.holds(clone), f.song->live.retains.clips.retained(clone)})
		    .to_equal(std::pair{false, false});
		expect(f.song->project.clip_places.take_written().empty()).to_be_true();
		expect(f.song->live.clip_stage.clone_sources.empty()).to_be_true();
		expect(f.song->live.clip_stage.moved.empty()).to_be_true();
		expect(ids_of(f.song->project.clip_places.session())).to_equal(ids_of(f.song->live.clips.session_clips));
	});

	it("follows a track move once", _ {
		spec::SongFixture f = spec::make_synth_song();
		(void)spec::add_session_synth(f, "SECOND");
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kSession);
		actionLogger.deleteAllLogs();
		const TrackId first = f.song->project.topology.tracks().front().id;
		Context ctx{*f.song, f.song->project};
		deluge::edits::MoveTrack move{first, 1};
		const uint32_t runs = f.song->live.track_list.runs;
		expect(deluge::edits::apply(ctx, move, deluge::edits::kTrackStep)).to_equal(Error::NONE);
		expect(std::pair{f.song->live.track_list.runs - runs, f.song->project.topology.tracks().back().id})
		    .to_equal(std::pair{uint32_t{1}, first});
		actionLogger.deleteAllLogs();
	});

	it("records removeSessionClipLowLevel's change into the open step", _ {
		spec::SongFixture f = spec::make_synth_song();
		Clip* clone = add_clone(f, 1);
		const ClipId id{clone->id()};
		deluge::project::CapturedVersions captured;
		{
			deluge::project::Transaction transaction{f.song->project};
			const deluge::edits::RecordInto recording{transaction};
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Edit};
			f.song->removeSessionClipLowLevel(clone, 1);
			captured = transaction.take();
		}
		f.song->deleteClipObject(clone, false, InstrumentRemoval::NONE);
		const auto& places = captured.of<ClipPlaceRecords>();
		expect(places.size()).to_equal(1UZ);
		expect(places.empty() ? 0U : std::to_underlying(places.front().key)).to_equal(std::to_underlying(id));
		if (!places.empty()) {
			expect(static_cast<bool>(places.front().after)).to_be_false(); // the place erased
		}
		expect(f.song->project.clip_places.holds(id)).to_be_false();
	});

	it("undoes a deleted session clip with instances back to its place, section and slots", _ {
		spec::SongFixture f = spec::make_synth_song();
		Clip* clone = add_clone(f, 1);
		const ClipId id{clone->id()};
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kSession);
		Context ctx{*f.song, f.song->project};
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			deluge::edits::AddInstance instance{track_of(f), {.clip = id, .pos = 0, .length = clone->loopLength()}};
			(void)instance.apply(ctx);
		}
		spec::seed_session_macro(*f.song, 4, {.kind = SessionMacroKind::CLIP_LAUNCH, .clip_id = clone->id()});
		actionLogger.deleteAllLogs();
		const uint8_t section = clone->section();
		deluge::edits::RemoveClip remove{id, 0, static_cast<uint8_t>(section + 1)};
		expect(deluge::edits::apply(ctx, remove, StepLabel{.type = ActionType::CLIP_EDIT})).to_equal(Error::NONE);
		expect(ids_of(f.song->live.clips.arrangement_only_clips)).to_equal(std::vector<uint32_t>{clone->id()});
		expect(macro_kind(*f.song, 4)).to_equal(SessionMacroKind::NO_MACRO);
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(ids_of(f.song->live.clips.session_clips)).to_equal(std::vector<uint32_t>{f.clip->id(), clone->id()});
		expect(f.song->live.clips.arrangement_only_clips.size()).to_equal(0UZ);
		expect(static_cast<int32_t>(clone->section())).to_equal(static_cast<int32_t>(section));
		expect(macro_kind(*f.song, 4)).to_equal(SessionMacroKind::CLIP_LAUNCH);
		expect(actionLogger.revert(AFTER, false, false)).to_be_true(); // and redoes
		expect(ids_of(f.song->live.clips.arrangement_only_clips)).to_equal(std::vector<uint32_t>{clone->id()});
		expect(ids_of(f.song->live.clips.session_clips)).to_equal(std::vector<uint32_t>{f.clip->id()});
		expect(static_cast<int32_t>(clone->section())).to_equal(static_cast<int32_t>(section + 1));
		expect(macro_kind(*f.song, 4)).to_equal(SessionMacroKind::NO_MACRO);
		actionLogger.deleteAllLogs();
	});

	it("undoes a move after a pass handed a clip in behind it", _ {
		spec::SongFixture f = spec::make_synth_song();
		Clip* clone = add_clone(f, 1);
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kSession);
		actionLogger.deleteAllLogs();
		Context ctx{*f.song, f.song->project};
		deluge::edits::MoveClip move{ClipId{clone->id()}, 0};
		expect(deluge::edits::apply(ctx, move, StepLabel{.type = ActionType::CLIP_EDIT})).to_equal(Error::NONE);
		actionLogger.closeAction(ActionType::CLIP_EDIT);
		// A pass's overdub clip, made with its own recipe and handed in at the front: its creation records nothing
		alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, f.song, f.clip);
		{
			const deluge::project::LaneWriteScope fresh{deluge::project::LaneWrite::Fresh}; // the render's make
			expect(f.clip->clone(stack, false)).to_equal(Error::NONE);
		}
		auto* made = static_cast<Clip*>(stack->getTimelineCounter());
		expect(deluge::channel::note_made_clip(*made, deluge::model::ClipList::Session, 0,
		                                       deluge::channel::MadeKind::OVERDUB))
		    .to_equal(true);
		deluge::channel::hand_in_made_clips(*f.song);
		expect(ids_of(f.song->live.clips.session_clips))
		    .to_equal(std::vector<uint32_t>{made->id(), clone->id(), f.clip->id()});
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(ids_of(f.song->live.clips.session_clips))
		    .to_equal(std::vector<uint32_t>{made->id(), f.clip->id(), clone->id()});
		expect(actionLogger.revert(AFTER, false, false)).to_be_true(); // and redoes, the made clip still in front
		expect(ids_of(f.song->live.clips.session_clips))
		    .to_equal(std::vector<uint32_t>{made->id(), clone->id(), f.clip->id()});
		actionLogger.deleteAllLogs();
	});

	it("keeps a removed clip while a step names it, and lets go of it once the last such step is freed", _ {
		spec::SongFixture f = spec::make_synth_song();
		Clip* clone = add_clone(f, 1);
		const ClipId id{clone->id()};
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kSession);
		actionLogger.deleteAllLogs();
		Context ctx{*f.song, f.song->project};
		deluge::edits::RemoveClip remove{id};
		expect(deluge::edits::apply(ctx, remove, StepLabel{.type = ActionType::CLIP_EDIT})).to_equal(Error::NONE);
		expect(f.song->live.unlisted_clips.holds(id)).to_be_true();
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(f.song->live.clips.session_clips[1]).to_equal(clone); // the same clip back
		expect(actionLogger.revert(AFTER, false, false)).to_be_true();
		expect(f.song->live.unlisted_clips.holds(id)).to_be_true(); // the redone step names it
		actionLogger.deleteAllLogs();
		expect(f.song->live.unlisted_clips.holds(id)).to_be_false();
	});

	it("makes a macro assignment its own undoable step, and two steps on different slots undo apart", _ {
		spec::SongFixture f = spec::make_synth_song();
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kSession);
		actionLogger.deleteAllLogs();
		Context ctx{*f.song, f.song->project};
		deluge::edits::SetSessionMacro first{1, {.kind = SessionMacroKind::CLIP_LAUNCH, .clip_id = f.clip->id()}};
		deluge::edits::SetSessionMacro second{2, {.kind = SessionMacroKind::SECTION, .section = 3}};
		expect(deluge::edits::apply(ctx, first, StepLabel{.type = ActionType::MISC})).to_equal(Error::NONE);
		actionLogger.closeAction(ActionType::MISC);
		expect(deluge::edits::apply(ctx, second, StepLabel{.type = ActionType::MISC})).to_equal(Error::NONE);
		actionLogger.closeAction(ActionType::MISC);
		expect(std::pair{macro_kind(*f.song, 1), macro_kind(*f.song, 2)})
		    .to_equal(std::pair{SessionMacroKind::CLIP_LAUNCH, SessionMacroKind::SECTION});
		// Slot 1 changed behind both steps: the second's undo, of slot 2 alone, goes ahead; the first's is refused
		{
			const deluge::project::LaneWriteScope behind{deluge::project::LaneWrite::Runtime}; // a write no step holds
			f.song->project.session_macros.write(deluge::project::kUnrecorded)->slots[1].kind =
			    SessionMacroKind::OUTPUT_CYCLE;
		}
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(std::pair{macro_kind(*f.song, 1), macro_kind(*f.song, 2)})
		    .to_equal(std::pair{SessionMacroKind::OUTPUT_CYCLE, SessionMacroKind::NO_MACRO});
		expect(actionLogger.revert(BEFORE, false, false)).to_be_false();
		expect(macro_kind(*f.song, 1)).to_equal(SessionMacroKind::OUTPUT_CYCLE);
		actionLogger.deleteAllLogs();
	});
});
// clang-format on

DELUGE_SPEC(clip_place_records_spec, clip_place_records)
