// A clip-wide edit's lanes through undo and redo: each lane it changed comes back node for node and in its clip value,
// a run of the edit merged into one step comes back as one, and a lane changed behind the record refuses the undo,
// left as it is.
#include "app/hosts.h"
#include "definitions_cxx.hpp"
#include "instruments/classic/cables.h"
#include "memory/heaps.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/consequence/consequence.h"
#include "model/consequence/consequence_edit.h"
#include "model/edits/clear_clip.h"
#include "model/edits/clear_note_row.h"
#include "model/edits/clear_song_automation.h"
#include "model/edits/clip_length.h"
#include "model/edits/delete_param_automation.h"
#include "model/edits/edit.h"
#include "model/edits/lane_capture.h"
#include "model/edits/lane_changes.h"
#include "model/edits/move_notes.h"
#include "model/edits/multiply_clip.h"
#include "model/edits/nudge_note.h"
#include "model/edits/record_pairs.h"
#include "model/edits/recording.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/set_clip_value.h"
#include "model/edits/set_euclidean_events.h"
#include "model/edits/set_note_row_length.h"
#include "model/edits/set_param_value.h"
#include "model/edits/set_patch_cable.h"
#include "model/edits/shift_clip.h"
#include "model/edits/shift_lane.h"
#include "model/edits/shift_note_row.h"
#include "model/edits/write_recorder.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/param_stack.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/row_target.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "modulation/automation/lane_ops.h"
#include "modulation/automation/working_copies.h"
#include "modulation/params/param.h"
#include "modulation/params/param_set.h"
#include "playback/playback_handler.h"
#include "plugin/types/param.h"
#include "ports/arrangement_edits.h"
#include "ports/automation_edits.h"
#include "ports/host_ports.h"
#include "processing/engines/audio_engine.h"
#include "processing/players/address_index.h"
#include "processing/players/player_block.h"
#include "processing/players/playing_value.h"
#include "processing/sound/sound_drum.h"
#include "project/baselines.h"
#include "project/capture_stores.h"
#include "project/clip_address.h"
#include "project/iterance.h"
#include "project/lane_write_scope.h"
#include "project/note_address.h"
#include "project/note_params.h"
#include "project/note_probability.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/param_node.h"
#include "project/topology/ids.h"
#include "storage/flash_storage.h"
#include "support/arranger_rig.h"
#include "support/song_fixture.h"
#include "support/transport_ticks.h"
#include "ui/scenes/bind/ports/automation_types.h"

#include "modulation/action/action_type.h"
#include "plugin/types/param.h"
#include "project/iterance.h"
#include "project/note_address.h"
#include "project/note_params.h"
#include "project/note_probability.h"
#include "project/param_node.h"
#include "project/topology/ids.h"
#include "project/while_recording.h"
#include "ui/scenes/bind/ports/arrangement_edits.h"
#include "ui/scenes/bind/ports/automation_edits.h"
#include <cstddef>
#include <cstdint>
#include <expected>
#include <initializer_list>
#include <optional>
#include <ostream>
#include <tuple>
#include <utility>
#include <vector>

#include "ui/scenes/root_kinds.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.instruments.classic.params;
import deluge.project.transaction;

using namespace deluge::ui::scenes;
namespace project = deluge::project;
namespace classic = deluge::instruments::classic;
namespace ar = deluge::ui::test::arranger;

namespace {

/// What undo and redo must give back of a lane: its nodes and its clip offset.
struct LaneSeen {
	std::vector<project::RelativeParamNode> nodes;
	int64_t clip_offset{0};
	bool operator==(const LaneSeen&) const = default;
};

std::ostream& operator<<(std::ostream& out, const LaneSeen& lane) {
	out << "{offset " << lane.clip_offset << ":";
	for (const project::RelativeParamNode& node : lane.nodes) {
		out << " " << node.pos << "=" << node.offset() << (node.interpolated() ? "i" : "");
	}
	return out << "}";
}

LaneSeen seen(Song& song, const project::ParamAddress& address) {
	const project::DocAutoParam* lane = song.project.resolve_param(address, deluge::edits::recorder());
	if (lane == nullptr) {
		return {.nodes = {}, .clip_offset = -1};
	}
	return {.nodes = {lane->nodes().begin(), lane->nodes().end()}, .clip_offset = lane->clip_offset};
}

std::vector<LaneSeen> seen_all(Song& song, const std::vector<project::ParamAddress>& addresses) {
	std::vector<LaneSeen> out;
	for (const project::ParamAddress& address : addresses) {
		out.push_back(seen(song, address));
	}
	return out;
}

/// Automates @p address with two regions, as the editor writes them, outside any step.
bool automate(Song& song, const project::ParamAddress& address, int32_t low, int32_t high) {
	deluge::edits::Context ctx{song, song.project};
	deluge::edits::SetParamValue first{address, low, deluge::project::WhileRecording::Record, 0, 12};
	deluge::edits::SetParamValue second{address, high, deluge::project::WhileRecording::Record, 30, 12};
	const bool written =
	    deluge::edits::apply(ctx, first) == Error::NONE && deluge::edits::apply(ctx, second) == Error::NONE;
	actionLogger.deleteAllLogs();
	return written;
}

project::ParamAddress synth_lane(const spec::SongFixture& f, project::ParamTarget target) {
	return project::ParamAddress::of(project::OwnerId::instrument(*f.instrument->id()), target, f.clip->id());
}

/// A synth clip automated on two params, its expression and a cable's depth; the addresses of those lanes.
std::vector<project::ParamAddress> automated_synth(spec::SongFixture& f) {
	const project::ParamAddress lpf = synth_lane(f, {project::ParamSpace::ENGINE, classic::params::kLpfFrequency});
	const project::ParamAddress resonance =
	    synth_lane(f, {project::ParamSpace::ENGINE, classic::params::kLpfResonance});
	std::vector<project::ParamAddress> lanes{lpf, resonance};
	(void)f.clip->paramManager.getOrCreateExpressionParamSet();
	lanes.push_back(synth_lane(f, {project::ParamSpace::EXPRESSION, deluge::plugin::ParamId{0}}));
	if (const std::optional<deluge::plugin::ParamId> depth =
	        classic::cable_depth_id(classic::PatchSource::LfoGlobal1, classic::params::kLpfFrequency)) {
		const project::ParamAddress cable = synth_lane(f, {project::ParamSpace::ENGINE, *depth});
		deluge::edits::Context ctx{*f.song, f.song->project};
		deluge::edits::SetPatchCable make{cable, 1 << 28, classic::Polarity::Bipolar,
		                                  deluge::project::WhileRecording::Record};
		if (deluge::edits::apply(ctx, make) == Error::NONE) {
			lanes.push_back(cable);
		}
	}
	for (const project::ParamAddress& lane : lanes) {
		(void)automate(*f.song, lane, 0x10000000, 0x30000000);
	}
	actionLogger.deleteAllLogs();
	return lanes;
}

Error shift_clip(spec::SongFixture& f, int32_t amount) {
	deluge::edits::Context ctx{*f.song, f.song->project};
	deluge::edits::ShiftClip shift{{f.clip->id()}, amount, true, true};
	return deluge::edits::apply(ctx, shift,
	                            deluge::edits::StepOpening{.type = ActionType::CLIP_HORIZONTAL_SHIFT,
	                                                       .addition = ActionAddition::ALLOWED,
	                                                       .join_same_scope_only = true});
}

/// A view as the root UI for the leg's life: an undo step opens only with a view as the current UI.
struct ViewUp {
	ViewUp() { deluge::app::change_root(deluge::ui::scenes::root_kind::kSession); }
	~ViewUp() { deluge::app::take_down_uis(); }
	ViewUp(const ViewUp&) = delete;
	ViewUp& operator=(const ViewUp&) = delete;
	ViewUp(ViewUp&&) = delete;
	ViewUp& operator=(ViewUp&&) = delete;
};

/// Sets the clip's length as the clip-length gesture does, a turn of its run.
Error set_clip_length(spec::SongFixture& f, uint32_t length) {
	deluge::edits::Context ctx{*f.song, f.song->project};
	deluge::edits::SetClipLength edit{{f.clip->id()}, length};
	return deluge::edits::apply_clip_length(ctx, edit, project::ClipId{f.clip->id()}, length);
}

Error multiply(spec::SongFixture& f) {
	deluge::edits::Context ctx{*f.song, f.song->project};
	deluge::edits::MultiplyClip edit{{f.clip->id()}};
	return deluge::edits::apply(
	    ctx, edit,
	    deluge::edits::StepOpening{.type = ActionType::CLIP_MULTIPLY, .addition = ActionAddition::NOT_ALLOWED});
}

/// Automates @p address with two short regions that end before tick 24, outside any step.
bool automate_early(Song& song, const project::ParamAddress& address) {
	deluge::edits::Context ctx{song, song.project};
	deluge::edits::SetParamValue first{address, 0x10000000, deluge::project::WhileRecording::Record, 0, 6};
	deluge::edits::SetParamValue second{address, 0x30000000, deluge::project::WhileRecording::Record, 8, 6};
	const bool written =
	    deluge::edits::apply(ctx, first) == Error::NONE && deluge::edits::apply(ctx, second) == Error::NONE;
	actionLogger.deleteAllLogs();
	return written;
}

project::ParamAddress drum_lpf(const spec::SongFixture& f, SoundDrum& drum) {
	return project::ParamAddress::of(project::OwnerId::drum(*drum.id()),
	                                 {project::ParamSpace::ENGINE, classic::params::kLpfFrequency}, f.clip->id());
}

/// The bytes the undo step of shortening a kit of 16 rows to 24 ticks holds: @p late rows automated past 24 and
/// @p early rows automated before it.
std::size_t kit_shortening_bytes(int late, int early) {
	spec::SongFixture f = spec::make_kit_song();
	spec::make_current(f.song);
	const ViewUp view;
	actionLogger.deleteAllLogs();
	for (int i = 0; i < 16; i++) {
		SoundDrum* drum = spec::add_drum<SoundDrum>(f);
		if (drum == nullptr) {
			continue;
		}
		if (i < late) {
			(void)automate(*f.song, drum_lpf(f, *drum), 0x10000000, 0x30000000);
		}
		else if (i < late + early) {
			(void)automate_early(*f.song, drum_lpf(f, *drum));
		}
	}
	const Error error = set_clip_length(f, 24);
	const ::Action* step = actionLogger.firstAction[BEFORE];
	const std::size_t bytes = error == Error::NONE && step != nullptr ? step->memory_bytes() : 0;
	actionLogger.deleteAllLogs();
	spec::make_current(nullptr);
	return bytes;
}

/// Whether the engine's set flags the lane at @p address automated (its bulk passes visit only flagged lanes).
bool flagged(Song& song, const project::ParamAddress& address) {
	const std::optional<deluge::bridge::LaneTarget> lane =
	    deluge::players::AddressIndex::instance().lane(song, address);
	if (!lane || lane->summary == nullptr) {
		return false;
	}
	const int32_t p = lane->param_id;
	return ((lane->summary->whichParamsAreAutomated[p >> 5] >> (p & 31)) & 1U) != 0;
}

/// The song volume's lane.
project::ParamAddress song_volume() {
	return {.owner = project::OwnerId::song(),
	        .space = project::ParamSpace::ENGINE,
	        .id = deluge::bridge::paramIdOf(deluge::modulation::params::Kind::UnpatchedGlobal,
	                                        deluge::modulation::params::UNPATCHED_VOLUME)};
}

/// A clear applied as the clip and row clears apply it: a step of its own.
Error clear(Song& song, deluge::edits::ReversibleEdit& edit) {
	deluge::edits::Context ctx{song, song.project};
	return deluge::edits::apply(
	    ctx, edit, deluge::edits::StepOpening{.type = ActionType::CLIP_CLEAR, .addition = ActionAddition::NOT_ALLOWED});
}

/// @return @p step's lane record (RecordPairs::set_lanes), or null.
const deluge::edits::RecordPairs* lane_record_of(const Action* step) {
	for (const Consequence* c = step != nullptr ? step->firstConsequence : nullptr; c != nullptr; c = c->next) {
		if (c->type != Consequence::CONSEQUENCE_EDIT) {
			continue;
		}
		const auto* pairs =
		    dynamic_cast<const deluge::edits::RecordPairs*>(static_cast<const ConsequenceEdit*>(c)->inverse());
		if (pairs != nullptr && pairs->holds_lanes()) {
			return pairs;
		}
	}
	return nullptr;
}

/// @return How many lane pairs @p step's lane record holds.
std::size_t lane_pairs_in(const Action* step) {
	const deluge::edits::RecordPairs* record = lane_record_of(step);
	return record != nullptr ? record->pairs().of<project::ParamLaneRecords>().size() : 0;
}

/// @return How many param manager pairs (a clip's, an owner's) the record pairs of @p step hold.
std::size_t manager_pairs_in(const Action* step) {
	std::size_t count = 0;
	for (const Consequence* c = step != nullptr ? step->firstConsequence : nullptr; c != nullptr; c = c->next) {
		if (c->type != Consequence::CONSEQUENCE_EDIT) {
			continue;
		}
		if (const auto* pairs =
		        dynamic_cast<const deluge::edits::RecordPairs*>(static_cast<const ConsequenceEdit*>(c)->inverse())) {
			count += pairs->pairs().of<project::ClipParamRecords>().size()
			         + pairs->pairs().of<project::BackedParamRecords>().size();
		}
	}
	return count;
}

/// @brief Moves @p address's clip offset by a write no step holds (a value the instrument sets as it plays).
/// @return The lane as the write leaves it.
LaneSeen offset_behind(Song& song, const project::ParamAddress& address) {
	if (project::DocAutoParam* lane = song.project.resolve_param(address, deluge::edits::recorder())) {
		const project::LaneWriteScope scope{project::LaneWrite::Runtime};
		lane->clip_offset += 1000;
	}
	return seen(song, address);
}

/// What undo and redo must give back of a lane held directly (a melodic row's MPE lane).
LaneSeen seen_lane(const project::DocAutoParam& lane) {
	return {.nodes = {lane.nodes().begin(), lane.nodes().end()}, .clip_offset = lane.clip_offset};
}

/// The song played for @p ms milliseconds: each millisecond's due ticks, then a render block.
void play_for(int ms) {
	for (int at = 0; at < ms; ++at) {
		deluge::ui::test::run_transport_ticks_until(AudioEngine::audioSampleTimer + 44);
		deluge::players::playBlock(*currentSong);
	}
}

/// A note of @p length at @p pos on @p f's clip's row at @p pitch (made if none), outside any step.
void note_at(spec::SongFixture& f, int32_t pitch, int32_t pos, int32_t length) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithNoteRow* row =
	    f.clip->getOrCreateNoteRowForYNote(pitch, setupModelStackWithTimelineCounter(memory, f.song, f.clip));
	if (row != nullptr && row->getNoteRowAllowNull() != nullptr) {
		(void)row->getNoteRow()->attemptNoteAdd(pos, length, 40, project::kProbabilityValueCount, project::Iterance{},
		                                        std::to_underlying(project::FillMode::OFF), row);
	}
}

/// The MPE lane (dimension 0) of @p f's clip's row at @p pitch, made with the row's set; null for no row.
project::DocAutoParam* mpe_lane(spec::SongFixture& f, int32_t pitch) {
	NoteRow* row = f.clip->getNoteRowForYNote(pitch);
	ExpressionParamSet* mpe = row != nullptr ? row->paramManager.getOrCreateExpressionParamSet() : nullptr;
	return mpe != nullptr ? mpe->docForParam(0) : nullptr;
}

/// Gives the MPE lane of @p f's clip's row at @p pitch nodes at @p positions, the i-th at (i + @p first) << 24,
/// outside any step.
void mpe_nodes(spec::SongFixture& f, int32_t pitch, std::initializer_list<int32_t> positions, int64_t first = 1) {
	project::DocAutoParam* lane = mpe_lane(f, pitch);
	if (lane == nullptr) {
		return;
	}
	{
		const project::LaneWriteScope scope{project::LaneWrite::Fresh};
		auto& nodes = lane->write_nodes();
		int64_t value = first;
		for (const int32_t pos : positions) {
			if (const auto at = nodes.insertSorted(pos)) {
				nodes[*at].pos = pos;
				nodes[*at].set_offset(value << 24);
			}
			++value;
		}
	}
	NoteRow* row = f.clip->getNoteRowForYNote(pitch);
	row->paramManager.getExpressionParamSet()->refreshAutomationFlags(
	    *row->paramManager.getExpressionParamSetSummary()); // as a write flags it
}

/// What undo and redo must give back of the MPE lane of @p f's clip's row at @p pitch: none for no row.
LaneSeen mpe_seen(spec::SongFixture& f, int32_t pitch) {
	NoteRow* row = f.clip->getNoteRowForYNote(pitch);
	ExpressionParamSet* mpe = row != nullptr ? row->paramManager.getExpressionParamSet() : nullptr;
	return mpe != nullptr ? seen_lane(*mpe->docForParam(0)) : LaneSeen{.nodes = {}, .clip_offset = -1};
}

/// Nudges the note at @p pos of @p f's clip's row at @p pitch by @p offset, its automation and MPE with it, as the
/// nudge gesture does: a step of its own.
Error nudge(spec::SongFixture& f, int32_t pitch, int32_t pos, int32_t offset) {
	NoteRow* row = f.clip->getNoteRowForYNote(pitch);
	const std::optional<project::NoteRowAddress> address =
	    row != nullptr ? deluge::bridge::address_of(*f.clip, *row) : std::nullopt;
	if (!address) {
		return Error::BUG;
	}
	deluge::edits::Context ctx{*f.song, f.song->project};
	deluge::edits::NudgeNote edit{*address, pos, offset, true, true};
	return deluge::edits::apply(
	    ctx, edit, deluge::edits::StepOpening{.type = ActionType::NOTE_NUDGE, .addition = ActionAddition::NOT_ALLOWED});
}

/// Moves the note at @p pos of @p f's clip's row at @p from to the row at pitch @p to, put down @p length long where
/// given, as the held notes' move does: a step of its own.
Error move_note(spec::SongFixture& f, int32_t from, int32_t pos, int32_t to, std::optional<int32_t> length) {
	NoteRow* row = f.clip->getNoteRowForYNote(from);
	const std::optional<project::NoteRowAddress> address =
	    row != nullptr ? deluge::bridge::address_of(*f.clip, *row) : std::nullopt;
	if (!address) {
		return Error::BUG;
	}
	std::vector<deluge::edits::NoteMove> moves;
	moves.push_back({.from = *address,
	                 .pos = pos,
	                 .to = project::PitchRow{.clip = project::ClipId{f.clip->id()}, .pitch = static_cast<int16_t>(to)},
	                 .length = length,
	                 .expression = {}});
	deluge::edits::Context ctx{*f.song, f.song->project};
	deluge::edits::MoveNotes edit{{f.clip->id()}, std::move(moves)};
	return deluge::edits::apply(
	    ctx, edit, deluge::edits::StepOpening{.type = ActionType::NOTE_EDIT, .addition = ActionAddition::NOT_ALLOWED});
}

/// One note's move for move_notes(): the note at @p pos of the row at @p from to the row at @p to.
struct Move {
	int32_t from;
	int32_t pos;
	int32_t to;
};

/// Moves every note @p moves names together, as the held notes' move does: a step of its own.
Error move_notes(spec::SongFixture& f, std::initializer_list<Move> moves) {
	std::vector<deluge::edits::NoteMove> held;
	for (const Move& move : moves) {
		NoteRow* row = f.clip->getNoteRowForYNote(move.from);
		const std::optional<project::NoteRowAddress> address =
		    row != nullptr ? deluge::bridge::address_of(*f.clip, *row) : std::nullopt;
		if (!address) {
			return Error::BUG;
		}
		held.push_back(
		    {.from = *address,
			 .pos = move.pos,
			 .to = project::PitchRow{.clip = project::ClipId{f.clip->id()}, .pitch = static_cast<int16_t>(move.to)},
			 .length = std::nullopt,
			 .expression = {}});
	}
	deluge::edits::Context ctx{*f.song, f.song->project};
	deluge::edits::MoveNotes edit{{f.clip->id()}, std::move(held)};
	return deluge::edits::apply(
	    ctx, edit, deluge::edits::StepOpening{.type = ActionType::NOTE_EDIT, .addition = ActionAddition::NOT_ALLOWED});
}

/// How many rows @p f's clip holds.
std::size_t rows_of(const spec::SongFixture& f) {
	return static_cast<std::size_t>(std::ssize(f.clip->noteRows));
}

/// How many notes @p f's clip's row at @p pitch holds; 0 for no row.
std::size_t notes_on(spec::SongFixture& f, int32_t pitch) {
	NoteRow* row = f.clip->getNoteRowForYNote(pitch);
	return row != nullptr ? row->notes().size() : 0;
}

/// Nudges the note at @p pos of the row at @p pitch by @p offset into the nudge step open, as a held run of notes on
/// several rows nudges: each row's nudge adds to the one step.
Error nudge_into_step(spec::SongFixture& f, int32_t pitch, int32_t pos, int32_t offset) {
	NoteRow* row = f.clip->getNoteRowForYNote(pitch);
	const std::optional<project::NoteRowAddress> address =
	    row != nullptr ? deluge::bridge::address_of(*f.clip, *row) : std::nullopt;
	if (!address) {
		return Error::BUG;
	}
	deluge::edits::Context ctx{*f.song, f.song->project};
	deluge::edits::NudgeNote edit{*address, pos, offset, true, true};
	return deluge::edits::apply(
	    ctx, edit, deluge::edits::StepOpening{.type = ActionType::NOTE_NUDGE, .addition = ActionAddition::ALLOWED});
}

bool undo() {
	return actionLogger.revert(BEFORE, false, false);
}

bool redo() {
	return actionLogger.revert(AFTER, false, false);
}

} // namespace

// clang-format off
describe lane_records("a clip-wide edit's lanes through undo and redo", ${
	it("restores every lane of a clip shift undone and redone", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const std::vector<project::ParamAddress> lanes = automated_synth(f);
		expect(lanes.size()).to_equal(std::size_t{4});
		const std::vector<LaneSeen> before = seen_all(*f.song, lanes);
		expect(shift_clip(f, 5)).to_equal(Error::NONE);
		const std::vector<LaneSeen> after = seen_all(*f.song, lanes);
		expect(after).not_().to_equal(before);
		expect(undo()).to_equal(true);
		expect(seen_all(*f.song, lanes)).to_equal(before);
		expect(redo()).to_equal(true);
		expect(seen_all(*f.song, lanes)).to_equal(after);
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("restores a kit row's lanes after its row shift", _ {
		spec::SongFixture f = spec::make_kit_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		SoundDrum* drum = spec::add_drum<SoundDrum>(f);
		NoteRow* row = f.clip->getNoteRowForDrum(drum);
		const project::ParamAddress lpf = project::ParamAddress::of(
		    project::OwnerId::drum(*drum->id()), {project::ParamSpace::ENGINE, classic::params::kLpfFrequency},
		    f.clip->id());
		expect(automate(*f.song, lpf, 0x10000000, 0x30000000)).to_equal(true);
		const LaneSeen before = seen(*f.song, lpf);
		const std::optional<project::NoteRowAddress> address = deluge::bridge::address_of(*f.clip, *row);
		expect(address.has_value()).to_equal(true);
		if (address) {
			deluge::edits::Context ctx{*f.song, f.song->project};
			deluge::edits::ShiftNoteRow shift{*address, 7, true, true};
			expect(deluge::edits::apply(ctx, shift,
			                            deluge::edits::StepOpening{.type = ActionType::NOTEROW_HORIZONTAL_SHIFT,
			                                                       .addition = ActionAddition::ALLOWED,
			                                                       .join_same_scope_only = true}))
			    .to_equal(Error::NONE);
			const LaneSeen after = seen(*f.song, lpf);
			expect(after).not_().to_equal(before);
			expect(undo()).to_equal(true);
			expect(seen(*f.song, lpf)).to_equal(before);
			expect(redo()).to_equal(true);
			expect(seen(*f.song, lpf)).to_equal(after);
		}
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("restores every lane of a run of three clip shifts undone as one step", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const std::vector<project::ParamAddress> lanes = automated_synth(f);
		const std::vector<LaneSeen> before = seen_all(*f.song, lanes);
		expect(shift_clip(f, 5)).to_equal(Error::NONE);
		expect(shift_clip(f, 3)).to_equal(Error::NONE);
		expect(shift_clip(f, -11)).to_equal(Error::NONE);
		expect(actionLogger.firstAction[BEFORE]).not_().to_be_null();
		const std::vector<LaneSeen> after = seen_all(*f.song, lanes);
		expect(undo()).to_equal(true);
		expect(seen_all(*f.song, lanes)).to_equal(before);
		expect(actionLogger.firstAction[BEFORE]).to_be_null();
		expect(redo()).to_equal(true);
		expect(seen_all(*f.song, lanes)).to_equal(after);
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("undoes the automation editor's lane shift", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const std::vector<project::ParamAddress> lanes = automated_synth(f);
		const LaneSeen before = seen(*f.song, lanes[0]);
		deluge::ports::automation_edits().shift(lanes[0], 5);
		const LaneSeen after = seen(*f.song, lanes[0]);
		expect(after).not_().to_equal(before);
		expect(undo()).to_equal(true);
		expect(seen(*f.song, lanes[0])).to_equal(before);
		expect(redo()).to_equal(true);
		expect(seen(*f.song, lanes[0])).to_equal(after);
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("refuses the undo of a lane changed behind its record, and leaves the lane", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const std::vector<project::ParamAddress> lanes = automated_synth(f);
		expect(shift_clip(f, 5)).to_equal(Error::NONE);
		expect(actionLogger.firstAction[BEFORE]).not_().to_be_null();
		project::DocAutoParam* lane = f.song->project.resolve_param(lanes[0], deluge::edits::recorder());
		expect(lane).not_().to_be_null();
		if (lane != nullptr) {
			{
				// A write the history holds no record of, as a slip would make it
				const project::LaneWriteScope scope{project::LaneWrite::Edit};
				std::ignore = lane->write_nodes().insertSorted(1);
			}
			const LaneSeen changed = seen(*f.song, lanes[0]);
			expect(undo()).to_equal(false);
			expect(seen(*f.song, lanes[0])).to_equal(changed);
			expect(actionLogger.firstAction[BEFORE]).not_().to_be_null();
		}
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});
	it("holds a clip shift's lanes as pairs of its step", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const std::vector<project::ParamAddress> lanes = automated_synth(f);
		expect(shift_clip(f, 5)).to_equal(Error::NONE);
		expect(lane_pairs_in(actionLogger.firstAction[BEFORE])).to_equal(lanes.size());
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("gives two lanes whose fields would overlap when packed their own merge scopes", _ {
		const project::ParamAddress row_one{.owner = project::OwnerId::note_row(7, 1),
		                                    .space = project::ParamSpace::EXPRESSION,
		                                    .id = deluge::plugin::ParamId{0}};
		const project::ParamAddress id_256{.owner = project::OwnerId::note_row(7, 0),
		                                   .space = project::ParamSpace::EXPRESSION,
		                                   .id = deluge::plugin::ParamId{256}};
		expect(deluge::edits::lane_scope(row_one)).not_().to_equal(deluge::edits::lane_scope(id_256));
	});

	it("joins a run of lane shifts into one step whose undo restores the lane", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const std::vector<project::ParamAddress> lanes = automated_synth(f);
		const LaneSeen before = seen(*f.song, lanes[0]);
		deluge::edits::Context ctx{*f.song, f.song->project};
		const auto length = static_cast<int32_t>(f.clip->loopLength());
		const deluge::edits::StepOpening opening{
		    .type = ActionType::CLIP_HORIZONTAL_SHIFT,
		    .addition = ActionAddition::ALLOWED,
		    .join_same_scope_only = true,
		    .run = deluge::edits::RunKey{.key = deluge::edits::MergeKey::LANE_SHIFT,
		                                 .scope = deluge::edits::lane_scope(lanes[0])}};
		for (int turn = 0; turn < 2; ++turn) {
			deluge::edits::ShiftLane edit{lanes[0], 3, length};
			expect(deluge::edits::apply(ctx, edit, opening)).to_equal(Error::NONE);
		}
		const LaneSeen after = seen(*f.song, lanes[0]);
		expect(after).not_().to_equal(before);
		expect(undo()).to_equal(true);
		expect(seen(*f.song, lanes[0])).to_equal(before);
		expect(actionLogger.firstAction[BEFORE]).to_be_null();
		expect(redo()).to_equal(true);
		expect(seen(*f.song, lanes[0])).to_equal(after);
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("refuses the undo of a shift whose lane's clip offset changed behind it", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const std::vector<project::ParamAddress> lanes = automated_synth(f);
		expect(shift_clip(f, 5)).to_equal(Error::NONE);
		const LaneSeen changed = offset_behind(*f.song, lanes[0]);
		expect(undo()).to_equal(false);
		expect(seen(*f.song, lanes[0])).to_equal(changed);
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("restores every lane of a clip shortening undone and redone", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const std::vector<project::ParamAddress> lanes = automated_synth(f);
		const std::vector<LaneSeen> before = seen_all(*f.song, lanes);
		expect(set_clip_length(f, 24)).to_equal(Error::NONE);
		const std::vector<LaneSeen> after = seen_all(*f.song, lanes);
		expect(after).not_().to_equal(before);
		expect(undo()).to_equal(true);
		expect(seen_all(*f.song, lanes)).to_equal(before);
		expect(redo()).to_equal(true);
		expect(seen_all(*f.song, lanes)).to_equal(after);
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("restores every lane of a lengthening with repeats, pingponged and not", _ {
		for (const bool pingpong : {false, true}) {
			spec::SongFixture f = spec::make_synth_song();
			spec::make_current(f.song);
			const ViewUp view;
			actionLogger.deleteAllLogs();
			const std::vector<project::ParamAddress> lanes = automated_synth(f);
			if (pingpong) {
				f.clip->sequenceDirectionMode = SequenceDirection::PINGPONG;
			}
			const std::vector<LaneSeen> before = seen_all(*f.song, lanes);
			expect(multiply(f)).to_equal(Error::NONE);
			const std::vector<LaneSeen> after = seen_all(*f.song, lanes);
			expect(after).not_().to_equal(before);
			expect(undo()).to_equal(true);
			expect(seen_all(*f.song, lanes)).to_equal(before);
			expect(redo()).to_equal(true);
			expect(seen_all(*f.song, lanes)).to_equal(after);
			actionLogger.deleteAllLogs();
			spec::make_current(nullptr);
		}
	});

	it("restores every lane of a run of length turns undone as one step", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const std::vector<project::ParamAddress> lanes = automated_synth(f);
		const uint32_t length = f.clip->loopLength();
		const std::vector<LaneSeen> before = seen_all(*f.song, lanes);
		expect(set_clip_length(f, 36)).to_equal(Error::NONE);
		expect(set_clip_length(f, length)).to_equal(Error::NONE);
		expect(set_clip_length(f, 24)).to_equal(Error::NONE);
		const std::vector<LaneSeen> after = seen_all(*f.song, lanes);
		expect(undo()).to_equal(true);
		expect(seen_all(*f.song, lanes)).to_equal(before);
		expect(f.clip->loopLength()).to_equal(length);
		expect(actionLogger.firstAction[BEFORE]).to_be_null();
		expect(redo()).to_equal(true);
		expect(seen_all(*f.song, lanes)).to_equal(after);
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("redoes a step whose length turns hold two lane records, a clip value write between them, while playing", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const std::vector<project::ParamAddress> lanes = automated_synth(f);
		const LaneSeen automated = seen(*f.song, lanes[0]);
		expect(automated.nodes.size()).to_be_greater_than(std::size_t{2});
		deluge::edits::Context ctx{*f.song, f.song->project};
		Action* step = actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::NOT_ALLOWED);
		expect(step).not_().to_be_null();
		if (step == nullptr || automated.nodes.size() <= 2) {
			return;
		}
		playbackHandler.playbackState = 0;
		playbackHandler.recording = RecordingMode::OFF;
		playbackHandler.setupPlaybackUsingInternalClock({.allow_count_in = false});
		play_for(5);
		const std::vector<LaneSeen> before = seen_all(*f.song, lanes);
		deluge::edits::SetClipLength first{{f.clip->id()}, static_cast<uint32_t>(automated.nodes[2].pos)};
		expect(deluge::edits::apply(ctx, first, step)).to_equal(Error::NONE);
		deluge::edits::SetClipValue volume{song_volume(), 0x10000000};
		expect(deluge::edits::apply(ctx, volume, step)).to_equal(Error::NONE);
		// Short enough that one node would remain: the trim clears the lane, keeping what plays as its base
		deluge::edits::SetClipLength second{{f.clip->id()}, static_cast<uint32_t>(automated.nodes[1].pos)};
		expect(deluge::edits::apply(ctx, second, step)).to_equal(Error::NONE);
		actionLogger.closeAction(ActionType::NOTE_EDIT);
		const std::vector<LaneSeen> after = seen_all(*f.song, lanes);
		expect(after[0].nodes.size()).to_equal(std::size_t{0});
		const int32_t at_trim = deluge::players::shownValue(*f.song, lanes[0]);
		expect(undo()).to_equal(true);
		expect(seen_all(*f.song, lanes)).to_equal(before);
		for (int ms = 0; ms < 8000 && deluge::players::shownValue(*f.song, lanes[0]) == at_trim; ++ms) {
			play_for(1);
		}
		expect(redo()).to_equal(true);
		expect(seen_all(*f.song, lanes)).to_equal(after);
		playbackHandler.endPlayback();
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("undoes a step whose later clip value write merges behind two lane records into the older one's lane", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const std::vector<project::ParamAddress> lanes = automated_synth(f);
		const std::vector<LaneSeen> before = seen_all(*f.song, lanes);
		deluge::edits::Context ctx{*f.song, f.song->project};
		Action* step = actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::NOT_ALLOWED);
		expect(step).not_().to_be_null();
		if (step == nullptr) {
			return;
		}
		deluge::edits::SetClipValue first{lanes[0], 0x10000000};
		expect(deluge::edits::apply(ctx, first, step)).to_equal(Error::NONE);
		deluge::edits::SetClipLength shorten{{f.clip->id()}, 36};
		expect(deluge::edits::apply(ctx, shorten, step)).to_equal(Error::NONE);
		deluge::edits::SetClipValue volume{song_volume(), 0x10000000};
		expect(deluge::edits::apply(ctx, volume, step)).to_equal(Error::NONE);
		deluge::edits::ShiftLane shift{lanes[1], 12, 36};
		expect(deluge::edits::apply(ctx, shift, step)).to_equal(Error::NONE);
		deluge::edits::SetClipValue second{lanes[0], 0x20000000};
		expect(deluge::edits::apply(ctx, second, step)).to_equal(Error::NONE);
		actionLogger.closeAction(ActionType::NOTE_EDIT);
		const std::vector<LaneSeen> after = seen_all(*f.song, lanes);
		expect(undo()).to_equal(true);
		expect(seen_all(*f.song, lanes)).to_equal(before);
		expect(redo()).to_equal(true);
		expect(seen_all(*f.song, lanes)).to_equal(after);
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("holds a clip shortening's lanes as pairs of its step", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const std::vector<project::ParamAddress> lanes = automated_synth(f);
		expect(set_clip_length(f, 24)).to_equal(Error::NONE);
		expect(lane_pairs_in(actionLogger.firstAction[BEFORE])).to_equal(lanes.size());
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("holds a multiply's lanes as pairs of its step", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const std::vector<project::ParamAddress> lanes = automated_synth(f);
		expect(multiply(f)).to_equal(Error::NONE);
		expect(lane_pairs_in(actionLogger.firstAction[BEFORE])).to_equal(lanes.size());
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("refuses the undo of a length change whose lane's clip offset changed behind it", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const std::vector<project::ParamAddress> lanes = automated_synth(f);
		expect(set_clip_length(f, 24)).to_equal(Error::NONE);
		const LaneSeen changed = offset_behind(*f.song, lanes[0]);
		expect(undo()).to_equal(false);
		expect(seen(*f.song, lanes[0])).to_equal(changed);
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("restores a row's lanes after its length change", _ {
		spec::SongFixture f = spec::make_kit_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		SoundDrum* drum = spec::add_drum<SoundDrum>(f);
		NoteRow* row = f.clip->getNoteRowForDrum(drum);
		const project::ParamAddress lpf = drum_lpf(f, *drum);
		expect(automate(*f.song, lpf, 0x10000000, 0x30000000)).to_equal(true);
		const LaneSeen before = seen(*f.song, lpf);
		const std::optional<project::NoteRowAddress> address = deluge::bridge::address_of(*f.clip, *row);
		expect(address.has_value()).to_equal(true);
		if (address) {
			deluge::edits::Context ctx{*f.song, f.song->project};
			deluge::edits::SetNoteRowLength edit{*address, 24};
			expect(deluge::edits::apply(ctx, edit,
			                            deluge::edits::StepOpening{.type = ActionType::NOTEROW_LENGTH_EDIT,
			                                                       .addition = ActionAddition::ALLOWED,
			                                                       .join_same_scope_only = true}))
			    .to_equal(Error::NONE);
			const LaneSeen after = seen(*f.song, lpf);
			expect(after).not_().to_equal(before);
			expect(undo()).to_equal(true);
			expect(seen(*f.song, lpf)).to_equal(before);
			expect(redo()).to_equal(true);
			expect(seen(*f.song, lpf)).to_equal(after);
		}
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("redoes a trim that cleared a lane while playing to the base it set", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const std::vector<project::ParamAddress> lanes = automated_synth(f);
		const LaneSeen automated = seen(*f.song, lanes[0]);
		expect(automated.nodes.size()).not_().to_equal(std::size_t{0});
		expect(automated.nodes.size()).not_().to_equal(std::size_t{1});
		if (automated.nodes.size() >= 2) {
			playbackHandler.playbackState = 0;
			playbackHandler.recording = RecordingMode::OFF;
			playbackHandler.setupPlaybackUsingInternalClock({.allow_count_in = false});
			play_for(5);
			const int32_t at_trim = deluge::players::shownValue(*f.song, lanes[0]);
			// Short enough that one node would remain: the trim clears the lane, keeping what plays as its base
			expect(set_clip_length(f, static_cast<uint32_t>(automated.nodes[1].pos))).to_equal(Error::NONE);
			const LaneSeen cleared = seen(*f.song, lanes[0]);
			expect(cleared.nodes.size()).to_equal(std::size_t{0});
			expect(undo()).to_equal(true);
			for (int ms = 0; ms < 8000 && deluge::players::shownValue(*f.song, lanes[0]) == at_trim; ++ms) {
				play_for(1);
			}
			expect(deluge::players::shownValue(*f.song, lanes[0])).not_().to_equal(at_trim);
			expect(redo()).to_equal(true);
			expect(seen(*f.song, lanes[0])).to_equal(cleared);
			playbackHandler.endPlayback();
		}
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("undoes a take's recorded automation while playing to the lane before the take, played from the playhead", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const std::vector<project::ParamAddress> lanes = automated_synth(f);
		const LaneSeen automated = seen(*f.song, lanes[0]);
		const std::optional<deluge::bridge::LaneTarget> lane = deluge::bridge::lane_exact(*f.song, lanes[0]);
		expect(lane.has_value()).to_equal(true);
		if (automated.nodes.size() >= 2 && lane) {
			playbackHandler.playbackState = 0;
			playbackHandler.recording = RecordingMode::OFF;
			playbackHandler.setupPlaybackUsingInternalClock({.allow_count_in = false});
			play_for(5);
			project::DocAutoParam* copy = deluge::modulation::makeWorkingCopy(*lane, 8).copy;
			expect(copy).not_().to_be_null();
			if (copy != nullptr) {
				{
					deluge::memory::RenderBlock block; // the render writes the take into its copy
					copy->write_nodes().clear();
					copy->clip_offset = 0;
					deluge::modulation::noteWorkingCopyWritten(*copy);
				}
				deluge::modulation::commitWorkingCopies();
				deluge::modulation::releaseWorkingCopies();
				actionLogger.closeAction(ActionType::RECORD);
				expect(seen(*f.song, lanes[0]).nodes.size()).to_equal(std::size_t{0});
				const int32_t held = deluge::players::shownValue(*f.song, lanes[0]);
				expect(undo()).to_equal(true);
				expect(seen(*f.song, lanes[0])).to_equal(automated);
				for (int ms = 0; ms < 8000 && deluge::players::shownValue(*f.song, lanes[0]) == held; ++ms) {
					play_for(1);
				}
				expect(deluge::players::shownValue(*f.song, lanes[0])).not_().to_equal(held);
			}
			playbackHandler.endPlayback();
		}
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("records only the lanes a kit's shortening changes", _ {
		const std::size_t late = kit_shortening_bytes(4, 0);
		const std::size_t late_and_early = kit_shortening_bytes(4, 8);
		const std::size_t fewer = kit_shortening_bytes(3, 0);
		expect(late).not_().to_equal(std::size_t{0});
		expect(late_and_early).to_equal(late);
		expect(fewer).not_().to_equal(late);
	});
	it("flags a cleared lane automated again when its clear is undone", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const std::vector<project::ParamAddress> lanes = automated_synth(f);
		const LaneSeen automated = seen(*f.song, lanes[0]);
		if (automated.nodes.size() >= 2) {
			// Its params' lanes (the cable's flags go by cable, not by param)
			const std::vector<project::ParamAddress> params{lanes[0], lanes[1], lanes[2]};
			expect(set_clip_length(f, static_cast<uint32_t>(automated.nodes[1].pos))).to_equal(Error::NONE);
			for (const project::ParamAddress& lane : params) {
				expect(flagged(*f.song, lane)).to_equal(false);
			}
			expect(undo()).to_equal(true);
			for (const project::ParamAddress& lane : params) {
				expect(flagged(*f.song, lane)).to_equal(true);
			}
		}
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});
	it("restores every lane of a clip's clear on undo", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const std::vector<project::ParamAddress> lanes = automated_synth(f);
		const std::vector<LaneSeen> before = seen_all(*f.song, lanes);
		deluge::edits::ClearClip edit{{f.clip->id()}, true, true};
		expect(clear(*f.song, edit)).to_equal(Error::NONE);
		const std::vector<LaneSeen> after = seen_all(*f.song, lanes);
		expect(after).not_().to_equal(before);
		expect(undo()).to_equal(true);
		expect(seen_all(*f.song, lanes)).to_equal(before);
		expect(redo()).to_equal(true);
		expect(seen_all(*f.song, lanes)).to_equal(after);
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("restores a row's lanes on undo of its clear", _ {
		spec::SongFixture f = spec::make_kit_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		SoundDrum* drum = spec::add_drum<SoundDrum>(f);
		NoteRow* row = f.clip->getNoteRowForDrum(drum);
		const project::ParamAddress lpf = drum_lpf(f, *drum);
		expect(automate(*f.song, lpf, 0x10000000, 0x30000000)).to_equal(true);
		const LaneSeen before = seen(*f.song, lpf);
		const std::optional<project::NoteRowAddress> address = deluge::bridge::address_of(*f.clip, *row);
		expect(address.has_value()).to_equal(true);
		if (address) {
			deluge::edits::ClearNoteRow edit{*address, true, true};
			expect(clear(*f.song, edit)).to_equal(Error::NONE);
			const LaneSeen after = seen(*f.song, lpf);
			expect(after).not_().to_equal(before);
			expect(undo()).to_equal(true);
			expect(seen(*f.song, lpf)).to_equal(before);
			expect(redo()).to_equal(true);
			expect(seen(*f.song, lpf)).to_equal(after);
		}
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("restores a melodic row's MPE on undo of a Euclidean fill", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithNoteRow* stack =
		    f.clip->getOrCreateNoteRowForYNote(60, setupModelStackWithTimelineCounter(memory, f.song, f.clip));
		NoteRow* row = stack != nullptr ? stack->getNoteRowAllowNull() : nullptr;
		ExpressionParamSet* mpe = row != nullptr ? row->paramManager.getOrCreateExpressionParamSet() : nullptr;
		expect(mpe).not_().to_be_null();
		if (mpe != nullptr) {
			project::DocAutoParam& lane = *mpe->docForParam(0);
			{
				const project::LaneWriteScope scope{project::LaneWrite::Fresh};
				std::ignore = lane.write_nodes().insertSorted(0);
				std::ignore = lane.write_nodes().insertSorted(24);
			}
			mpe->refreshAutomationFlags(*row->paramManager.getExpressionParamSetSummary()); // as a write flags it
			const LaneSeen before = seen_lane(lane);
			const std::optional<project::NoteRowAddress> address = deluge::bridge::address_of(*f.clip, *row);
			expect(address.has_value()).to_equal(true);
			if (address) {
				const int32_t length = static_cast<int32_t>(f.clip->loopLength());
				deluge::edits::SetEuclideanEvents edit{*address, 4, 16, length, static_cast<uint32_t>(length / 16)};
				deluge::edits::Context ctx{*f.song, f.song->project};
				expect(deluge::edits::apply(ctx, edit,
				                            deluge::edits::StepOpening{.type = ActionType::EUCLIDEAN_NUM_EVENTS_EDIT,
				                                                       .addition = ActionAddition::ALLOWED,
				                                                       .join_same_scope_only = true}))
				    .to_equal(Error::NONE);
				const LaneSeen after = seen_lane(lane);
				expect(after.nodes.size()).to_equal(std::size_t{0});
				expect(undo()).to_equal(true);
				expect(seen_lane(lane)).to_equal(before);
				expect(redo()).to_equal(true);
				expect(seen_lane(lane)).to_equal(after);
			}
		}
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("restores one deleted lane's nodes and clip value", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const std::vector<project::ParamAddress> lanes = automated_synth(f);
		const LaneSeen before = seen(*f.song, lanes[0]);
		deluge::edits::Context ctx{*f.song, f.song->project};
		deluge::edits::DeleteParamAutomation edit{lanes[0]};
		expect(deluge::edits::apply(ctx, edit)).to_equal(Error::NONE);
		const LaneSeen after = seen(*f.song, lanes[0]);
		expect(after.nodes.size()).to_equal(std::size_t{0});
		expect(undo()).to_equal(true);
		expect(seen(*f.song, lanes[0])).to_equal(before);
		expect(redo()).to_equal(true);
		expect(seen(*f.song, lanes[0])).to_equal(after);
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("restores a cable and its depth's lane on undo of a clear that removed the cable", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const std::optional<deluge::plugin::ParamId> depth =
		    classic::cable_depth_id(classic::PatchSource::LfoGlobal1, classic::params::kLpfResonance);
		expect(depth.has_value()).to_equal(true);
		const project::ParamAddress cable = synth_lane(f, {project::ParamSpace::ENGINE, *depth});
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		(void)f.instrument->setActiveClip(setupModelStackWithTimelineCounter(memory, f.song, f.clip));
		deluge::edits::Context ctx{*f.song, f.song->project};
		deluge::edits::SetPatchCable make{cable, 1 << 28, classic::Polarity::Bipolar, deluge::project::WhileRecording::Record};
		expect(deluge::edits::apply(ctx, make)).to_equal(Error::NONE);
		expect(automate(*f.song, cable, 0x10000000, 0x30000000)).to_equal(true);
		// A depth of nothing under the automation: the clear leaves the cable nothing, and it goes
		if (project::DocAutoParam* lane = f.song->project.resolve_param(cable, deluge::edits::recorder())) {
			const project::LaneWriteScope scope{project::LaneWrite::Load};
			project::set_base(*lane, project::baseline_for(f.song->project, cable), 0);
		}
		const LaneSeen before = seen(*f.song, cable);
		deluge::edits::DeleteParamAutomation edit{cable};
		expect(deluge::edits::apply(ctx, edit)).to_equal(Error::NONE);
		expect(seen(*f.song, cable).clip_offset).to_equal(-1);
		expect(undo()).to_equal(true);
		expect(seen(*f.song, cable)).to_equal(before);
		expect(redo()).to_equal(true);
		expect(seen(*f.song, cable).clip_offset).to_equal(-1);
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("holds a clip clear's lanes as pairs of its step", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const std::vector<project::ParamAddress> lanes = automated_synth(f);
		deluge::edits::ClearClip edit{{f.clip->id()}, true, true};
		expect(clear(*f.song, edit)).to_equal(Error::NONE);
		expect(lane_pairs_in(actionLogger.firstAction[BEFORE])).to_equal(lanes.size());
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("holds a song clear's lanes as pairs and no manager pair", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		expect(automate(*f.song, song_volume(), 0x10000000, 0x30000000)).to_equal(true);
		(void)automated_synth(f);
		actionLogger.deleteAllLogs();
		deluge::edits::ClearSongAutomation edit;
		deluge::edits::Context ctx{*f.song, f.song->project};
		expect(deluge::edits::apply(
		           ctx, edit,
		           deluge::edits::StepOpening{.type = ActionType::ARRANGEMENT_CLEAR,
		                                      .addition = ActionAddition::NOT_ALLOWED}))
		    .to_equal(Error::NONE);
		expect(manager_pairs_in(actionLogger.firstAction[BEFORE])).to_equal(0UZ);
		expect(lane_pairs_in(actionLogger.firstAction[BEFORE])).to_equal(1UZ);
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("refuses the undo of a clear whose lane's clip offset changed behind it", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const std::vector<project::ParamAddress> lanes = automated_synth(f);
		deluge::edits::ClearClip edit{{f.clip->id()}, true, true};
		expect(clear(*f.song, edit)).to_equal(Error::NONE);
		const LaneSeen changed = offset_behind(*f.song, lanes[0]);
		expect(undo()).to_equal(false);
		expect(seen(*f.song, lanes[0])).to_equal(changed);
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("clears the history on a clip clear no step holds", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		(void)automated_synth(f);
		expect(shift_clip(f, 1)).to_equal(Error::NONE); // a step the history holds
		expect(actionLogger.firstAction[BEFORE]).not_().to_be_null();
		expect(actionLogger.history_broken()).to_equal(false);
		deluge::edits::ClearClip edit{{f.clip->id()}, true, true};
		deluge::edits::Context ctx{*f.song, f.song->project};
		expect(deluge::edits::apply(ctx, edit, nullptr)).to_equal(Error::NONE);
		expect(actionLogger.history_broken()).to_equal(true);
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("clears the song's automation from the editor in one exact step", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const project::ParamAddress volume = song_volume();
		expect(automate(*f.song, volume, 0x10000000, 0x30000000)).to_equal(true);
		const LaneSeen before = seen(*f.song, volume);
		deluge::ports::automation_edits().clear_all(
		    deluge::ui::scenes::bind::LaneOwner{.owner = project::OwnerId::song()});
		const LaneSeen after = seen(*f.song, volume);
		expect(after.nodes.size()).to_equal(std::size_t{0});
		expect(undo()).to_equal(true);
		expect(seen(*f.song, volume)).to_equal(before);
		expect(actionLogger.firstAction[BEFORE]).to_be_null();
		expect(redo()).to_equal(true);
		expect(seen(*f.song, volume)).to_equal(after);
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("restores the arrangement's instances and the song's lanes on undo of its clear", _ {
		ar::Rig rig{ar::SongKind::ARRANGED};
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kArranger);
		const bool saved = FlashStorage::automationClear;
		FlashStorage::automationClear = false;
		const project::ParamAddress volume = song_volume();
		expect(automate(*currentSong, volume, 0x10000000, 0x30000000)).to_equal(true);
		const LaneSeen before = seen(*currentSong, volume);
		const std::size_t instances = ar::instances(0).size();
		deluge::ports::arrangement_edits().clear_arrangement();
		const LaneSeen after = seen(*currentSong, volume);
		expect(after.nodes.size()).to_equal(std::size_t{0});
		expect(ar::instances(0).size()).to_equal(std::size_t{0});
		expect(undo()).to_equal(true);
		expect(seen(*currentSong, volume)).to_equal(before);
		expect(ar::instances(0).size()).to_equal(instances);
		expect(redo()).to_equal(true);
		expect(seen(*currentSong, volume)).to_equal(after);
		FlashStorage::automationClear = saved;
	});

	it("refuses the undo of a clear whose lane changed behind its record, and leaves the lane", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const std::vector<project::ParamAddress> lanes = automated_synth(f);
		deluge::edits::ClearClip edit{{f.clip->id()}, true, true};
		expect(clear(*f.song, edit)).to_equal(Error::NONE);
		project::DocAutoParam* lane = f.song->project.resolve_param(lanes[0], deluge::edits::recorder());
		expect(lane).not_().to_be_null();
		if (lane != nullptr) {
			{
				const project::LaneWriteScope scope{project::LaneWrite::Edit};
				std::ignore = lane->write_nodes().insertSorted(1);
			}
			const LaneSeen changed = seen(*f.song, lanes[0]);
			expect(undo()).to_equal(false);
			expect(seen(*f.song, lanes[0])).to_equal(changed);
		}
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});
	it("redoes a lane's record after a snapshot step before it is undone and redone", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const std::vector<project::ParamAddress> lanes = automated_synth(f);
		deluge::edits::Context ctx{*f.song, f.song->project};
		// A step that snapshots the lane (a region write), then one that records it (the lane's delete)
		deluge::edits::SetParamValue write{lanes[0], 0x20000000, deluge::project::WhileRecording::Record, 48, 12};
		expect(deluge::edits::apply(ctx, write)).to_equal(Error::NONE);
		const LaneSeen written = seen(*f.song, lanes[0]);
		deluge::edits::DeleteParamAutomation remove{lanes[0]};
		expect(deluge::edits::apply(ctx, remove)).to_equal(Error::NONE);
		const LaneSeen removed = seen(*f.song, lanes[0]);
		expect(undo()).to_equal(true);
		expect(undo()).to_equal(true);
		expect(redo()).to_equal(true);
		expect(seen(*f.song, lanes[0])).to_equal(written);
		expect(redo()).to_equal(true);
		expect(seen(*f.song, lanes[0])).to_equal(removed);
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});
	it("restores a row's MPE on undo of two of its notes moved off it together", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		note_at(f, 60, 0, 12);
		note_at(f, 60, 24, 12);
		mpe_nodes(f, 60, {0, 6, 24, 30});
		note_at(f, 64, 48, 6);
		(void)mpe_lane(f, 64);
		actionLogger.deleteAllLogs();
		const std::vector<LaneSeen> before{mpe_seen(f, 60), mpe_seen(f, 64)};
		expect(move_notes(f, {{.from = 60, .pos = 0, .to = 64}, {.from = 60, .pos = 24, .to = 64}}))
		    .to_equal(Error::NONE);
		const std::vector<LaneSeen> after{mpe_seen(f, 60), mpe_seen(f, 64)};
		expect(after).not_().to_equal(before);
		expect(undo()).to_equal(true);
		expect(std::vector<LaneSeen>{mpe_seen(f, 60), mpe_seen(f, 64)}).to_equal(before);
		expect(redo()).to_equal(true);
		expect(std::vector<LaneSeen>{mpe_seen(f, 60), mpe_seen(f, 64)}).to_equal(after);
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});
	it("restores every row's MPE on undo of a chord moved up a row", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		note_at(f, 60, 0, 12);
		mpe_nodes(f, 60, {0, 6});
		note_at(f, 62, 0, 12);
		mpe_nodes(f, 62, {0, 6}, 3);
		note_at(f, 64, 48, 6);
		(void)mpe_lane(f, 64);
		actionLogger.deleteAllLogs();
		const std::vector<LaneSeen> before{mpe_seen(f, 60), mpe_seen(f, 62), mpe_seen(f, 64)};
		expect(move_notes(f, {{.from = 60, .pos = 0, .to = 62}, {.from = 62, .pos = 0, .to = 64}}))
		    .to_equal(Error::NONE);
		const std::vector<LaneSeen> after{mpe_seen(f, 60), mpe_seen(f, 62), mpe_seen(f, 64)};
		expect(after).not_().to_equal(before);
		expect(undo()).to_equal(true);
		expect(std::vector<LaneSeen>{mpe_seen(f, 60), mpe_seen(f, 62), mpe_seen(f, 64)}).to_equal(before);
		expect(redo()).to_equal(true);
		expect(std::vector<LaneSeen>{mpe_seen(f, 60), mpe_seen(f, 62), mpe_seen(f, 64)}).to_equal(after);
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});
	it("restores the clip's lanes on undo of notes on two rows nudged in one step", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const project::ParamAddress lpf = synth_lane(f, {project::ParamSpace::ENGINE, classic::params::kLpfFrequency});
		(void)automate(*f.song, lpf, 0x10000000, 0x30000000);
		{
			deluge::edits::Context ctx{*f.song, f.song->project};
			deluge::edits::SetParamValue first{lpf, 0x28000000, deluge::project::WhileRecording::Record, 12, 4};
			expect(deluge::edits::apply(ctx, first)).to_equal(Error::NONE);
			deluge::edits::SetParamValue second{lpf, 0x18000000, deluge::project::WhileRecording::Record, 36, 4};
			expect(deluge::edits::apply(ctx, second)).to_equal(Error::NONE);
		}
		note_at(f, 60, 12, 6);
		note_at(f, 62, 36, 6);
		actionLogger.deleteAllLogs();
		const LaneSeen before = seen(*f.song, lpf);
		expect(nudge_into_step(f, 60, 12, 1)).to_equal(Error::NONE);
		expect(nudge_into_step(f, 62, 36, 1)).to_equal(Error::NONE);
		const LaneSeen after = seen(*f.song, lpf);
		expect(after).not_().to_equal(before);
		expect(undo()).to_equal(true);
		expect(seen(*f.song, lpf)).to_equal(before);
		expect(redo()).to_equal(true);
		expect(seen(*f.song, lpf)).to_equal(after);
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});
	it("undoes a recorded edit after a snapshot step that deleted its lane is undone", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const std::vector<project::ParamAddress> lanes = automated_synth(f);
		const LaneSeen before = seen(*f.song, lanes[0]);
		expect(shift_clip(f, 5)).to_equal(Error::NONE);
		const LaneSeen shifted = seen(*f.song, lanes[0]);
		{
			// The snapshot path's delete (a knob turned with shift while recording), a step of its own
			Action* step = actionLogger.getNewAction(ActionType::AUTOMATION_DELETE, ActionAddition::NOT_ALLOWED);
			expect(step).not_().to_be_null();
			const std::optional<deluge::bridge::LaneTarget> target = deluge::bridge::lane_exact(*f.song, lanes[0]);
			expect(target.has_value()).to_equal(true);
			if (step != nullptr && target) {
				const project::LaneWriteScope scope{project::LaneWrite::Edit};
				const deluge::edits::ParamStoresShield own_records{f.song->project}; // its step's consequence holds the lane
				deluge::automation::delete_automation(*target, step, true);
			}
			actionLogger.closeAction(ActionType::AUTOMATION_DELETE);
		}
		expect(seen(*f.song, lanes[0]).nodes.size()).to_equal(std::size_t{0});
		expect(undo()).to_equal(true);
		expect(seen(*f.song, lanes[0])).to_equal(shifted);
		expect(undo()).to_equal(true);
		expect(seen(*f.song, lanes[0])).to_equal(before);
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});
	it("undoes an arrangement record's trim of the song's lanes after the take records over them", _ {
		ar::Rig rig{ar::SongKind::ARRANGED};
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kArranger);
		const project::ParamAddress volume = song_volume();
		expect(automate(*currentSong, volume, 0x10000000, 0x30000000)).to_equal(true);
		const LaneSeen before = seen(*currentSong, volume);
		actionLogger.deleteAllLogs();
		Action* step = actionLogger.getNewAction(ActionType::ARRANGEMENT_RECORD, ActionAddition::NOT_ALLOWED);
		expect(step).not_().to_be_null();
		if (step != nullptr) {
			currentSong->clearArrangementBeyondPos(4, step);
			// The take's recording lands on the song lane with no step of its own: its commit folds into the newest
			{
				deluge::edits::LaneCapture commit{*currentSong};
				const project::LaneWriteScope scope{project::LaneWrite::RecordingCommit};
				project::DocAutoParam* lane = currentSong->project.resolve_param(volume, deluge::edits::recorder());
				expect(lane).not_().to_be_null();
				if (lane != nullptr) {
					if (const auto at = lane->write_nodes().insertSorted(2)) {
						lane->write_nodes()[*at].pos = 2;
					}
				}
			}
			actionLogger.closeAction(ActionType::ARRANGEMENT_RECORD);
		}
		expect(undo()).to_equal(true);
		expect(seen(*currentSong, volume)).to_equal(before);
		actionLogger.deleteAllLogs();
	});
	it("a nudge onto a neighbour restores the neighbour on undo", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const project::ParamAddress lpf = synth_lane(f, {project::ParamSpace::ENGINE, classic::params::kLpfFrequency});
		(void)automate(*f.song, lpf, 0x10000000, 0x30000000);
		{
			deluge::edits::Context ctx{*f.song, f.song->project};
			deluge::edits::SetParamValue neighbour{lpf, 0x28000000, deluge::project::WhileRecording::Record, 13, 4};
			expect(deluge::edits::apply(ctx, neighbour)).to_equal(Error::NONE);
		}
		note_at(f, 60, 12, 6);
		mpe_nodes(f, 60, {12, 13, 16});
		actionLogger.deleteAllLogs();
		const std::vector<LaneSeen> before{seen(*f.song, lpf), mpe_seen(f, 60)};
		expect(nudge(f, 60, 12, 1)).to_equal(Error::NONE);
		const std::vector<LaneSeen> after{seen(*f.song, lpf), mpe_seen(f, 60)};
		expect(after).not_().to_equal(before);
		expect(undo()).to_equal(true);
		expect(std::vector<LaneSeen>{seen(*f.song, lpf), mpe_seen(f, 60)}).to_equal(before);
		expect(redo()).to_equal(true);
		expect(std::vector<LaneSeen>{seen(*f.song, lpf), mpe_seen(f, 60)}).to_equal(after);
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("a nudge across the loop edge", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const project::ParamAddress lpf = synth_lane(f, {project::ParamSpace::ENGINE, classic::params::kLpfFrequency});
		(void)automate(*f.song, lpf, 0x10000000, 0x30000000);
		const auto length = static_cast<int32_t>(f.clip->loopLength());
		{
			deluge::edits::Context ctx{*f.song, f.song->project};
			deluge::edits::SetParamValue last{lpf, 0x28000000, deluge::project::WhileRecording::Record, length - 6, 5};
			expect(deluge::edits::apply(ctx, last)).to_equal(Error::NONE);
		}
		note_at(f, 60, 0, 6);
		actionLogger.deleteAllLogs();
		const LaneSeen before = seen(*f.song, lpf);
		expect(nudge(f, 60, 0, -1)).to_equal(Error::NONE);
		const LaneSeen after = seen(*f.song, lpf);
		expect(after).not_().to_equal(before);
		expect(undo()).to_equal(true);
		expect(seen(*f.song, lpf)).to_equal(before);
		expect(redo()).to_equal(true);
		expect(seen(*f.song, lpf)).to_equal(after);
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("moving notes over another note's expression restores that expression on undo", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		note_at(f, 60, 24, 12);
		mpe_nodes(f, 60, {24, 30});
		note_at(f, 62, 0, 12);
		mpe_nodes(f, 62, {0, 6, 24, 30}, 3); // the destination's nodes where the moved note lands
		actionLogger.deleteAllLogs();
		const std::vector<LaneSeen> before{mpe_seen(f, 60), mpe_seen(f, 62)};
		expect(move_note(f, 60, 24, 62, std::nullopt)).to_equal(Error::NONE);
		const std::vector<LaneSeen> after{mpe_seen(f, 60), mpe_seen(f, 62)};
		expect(after).not_().to_equal(before);
		expect(undo()).to_equal(true);
		expect(std::vector<LaneSeen>{mpe_seen(f, 60), mpe_seen(f, 62)}).to_equal(before);
		expect(redo()).to_equal(true);
		expect(std::vector<LaneSeen>{mpe_seen(f, 60), mpe_seen(f, 62)}).to_equal(after);
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("a moved region past the gap restores the dropped nodes", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		note_at(f, 60, 0, 12);
		mpe_nodes(f, 60, {0, 6, 20});
		note_at(f, 62, 10, 6); // the destination's gap ends at 10: the node at 20 does not fit
		(void)mpe_lane(f, 62);
		actionLogger.deleteAllLogs();
		const std::vector<LaneSeen> before{mpe_seen(f, 60), mpe_seen(f, 62)};
		expect(move_note(f, 60, 0, 62, 8)).to_equal(Error::NONE);
		const std::vector<LaneSeen> after{mpe_seen(f, 60), mpe_seen(f, 62)};
		expect(after.at(1).nodes.size()).to_equal(std::size_t{2});
		expect(undo()).to_equal(true);
		expect(std::vector<LaneSeen>{mpe_seen(f, 60), mpe_seen(f, 62)}).to_equal(before);
		expect(redo()).to_equal(true);
		expect(std::vector<LaneSeen>{mpe_seen(f, 60), mpe_seen(f, 62)}).to_equal(after);
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});
	it("undoes a screen transpose past an older step of the same clip", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		note_at(f, 60, 0, 12);
		note_at(f, 64, 24, 12);
		mpe_nodes(f, 60, {0, 6});
		actionLogger.deleteAllLogs();
		const LaneSeen mpe = mpe_seen(f, 60);
		const int16_t colour = f.clip->colourOffset();
		expect(deluge::ports::host_ports().clip_writes->recolour_clip(project::ClipAddress{.clip_id = f.clip->id()}, 2)).to_be_true();
		expect(move_notes(f, {{.from = 60, .pos = 0, .to = 62}, {.from = 64, .pos = 24, .to = 66}})).to_equal(Error::NONE);
		expect(notes_on(f, 62)).to_equal(1UZ);
		expect(undo()).to_equal(true);
		expect(notes_on(f, 60)).to_equal(1UZ);
		expect(notes_on(f, 64)).to_equal(1UZ);
		expect(mpe_seen(f, 60)).to_equal(mpe);
		expect(f.clip->colourOffset()).not_().to_equal(colour);
		expect(undo()).to_equal(true);
		expect(f.clip->colourOffset()).to_equal(colour);
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});
	it("drops the rows a move made when it is undone", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		note_at(f, 60, 0, 12);
		actionLogger.deleteAllLogs();
		const std::size_t rows = rows_of(f);
		expect(move_note(f, 60, 0, 62, std::nullopt)).to_equal(Error::NONE);
		expect(rows_of(f)).to_equal(rows + 1);
		expect(undo()).to_equal(true);
		expect(rows_of(f)).to_equal(rows);
		expect(redo()).to_equal(true);
		expect(notes_on(f, 62)).to_equal(1UZ);
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});
	it("refuses a move's undo where a write no step holds changed a row the move made", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		note_at(f, 60, 0, 12);
		actionLogger.deleteAllLogs();
		expect(move_note(f, 60, 0, 62, std::nullopt)).to_equal(Error::NONE);
		{
			const project::LaneWriteScope behind{project::LaneWrite::Fresh}; // a write no step holds
			note_at(f, 62, 48, 6);
		}
		expect(undo()).to_equal(false);
		expect(notes_on(f, 62)).to_equal(2UZ);
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});
	it("undoes a joined transpose that moved a note off a row it made, and redoes it", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		note_at(f, 60, 0, 12);
		mpe_nodes(f, 60, {0, 6});
		actionLogger.deleteAllLogs();
		const LaneSeen mpe = mpe_seen(f, 60);
		const std::size_t rows = rows_of(f);
		const auto turn = [&](int32_t from, int32_t to) {
			NoteRow* row = f.clip->getNoteRowForYNote(from);
			std::vector<deluge::edits::NoteMove> moves;
			moves.push_back({.from = *deluge::bridge::address_of(*f.clip, *row), .pos = 0, .to = project::PitchRow{.clip = project::ClipId{f.clip->id()}, .pitch = static_cast<int16_t>(to)}, .length = std::nullopt, .expression = {}});
			deluge::edits::Context ctx{*f.song, f.song->project};
			deluge::edits::MoveNotes edit{{f.clip->id()}, std::move(moves)};
			return deluge::edits::apply(ctx, edit, deluge::edits::StepOpening{.type = ActionType::NOTE_EDIT, .addition = ActionAddition::ALLOWED});
		};
		expect(turn(60, 62)).to_equal(Error::NONE);
		expect(turn(62, 64)).to_equal(Error::NONE);
		expect(actionLogger.firstAction[BEFORE]->nextAction).to_be_null(); // one step
		const LaneSeen moved = mpe_seen(f, 64);
		expect(moved.nodes.size()).to_equal(2UZ);
		expect(undo()).to_equal(true);
		expect(mpe_seen(f, 60)).to_equal(mpe);
		expect(rows_of(f)).to_equal(rows);
		expect(redo()).to_equal(true);
		expect(mpe_seen(f, 64)).to_equal(moved);
		expect(notes_on(f, 64)).to_equal(1UZ);
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});
	it("undoes a joined transpose whose second turn moves MPE on a row its first turn made", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		note_at(f, 60, 0, 12);
		note_at(f, 61, 24, 12);
		note_at(f, 62, 48, 12);
		mpe_nodes(f, 60, {0, 6});
		mpe_nodes(f, 61, {24, 30}, 3);
		mpe_nodes(f, 62, {48, 54}, 5);
		actionLogger.deleteAllLogs();
		const std::vector<LaneSeen> before{mpe_seen(f, 60), mpe_seen(f, 61), mpe_seen(f, 62)};
		const std::size_t rows = rows_of(f);
		const auto turn = [&](std::initializer_list<std::pair<int32_t, int32_t>> notes) {
			std::vector<deluge::edits::NoteMove> moves;
			for (const auto& [pitch, pos] : notes) {
				NoteRow* row = f.clip->getNoteRowForYNote(pitch);
				moves.push_back({.from = *deluge::bridge::address_of(*f.clip, *row), .pos = pos, .to = project::PitchRow{.clip = project::ClipId{f.clip->id()}, .pitch = static_cast<int16_t>(pitch + 1)}, .length = std::nullopt, .expression = {}});
			}
			deluge::edits::Context ctx{*f.song, f.song->project};
			deluge::edits::MoveNotes edit{{f.clip->id()}, std::move(moves)};
			return deluge::edits::apply(ctx, edit, deluge::edits::StepOpening{.type = ActionType::NOTE_EDIT, .addition = ActionAddition::ALLOWED});
		};
		expect(turn({{60, 0}, {61, 24}, {62, 48}})).to_equal(Error::NONE);
		expect(turn({{61, 0}, {62, 24}, {63, 48}})).to_equal(Error::NONE);
		expect(actionLogger.firstAction[BEFORE]->nextAction).to_be_null(); // one step
		const std::vector<LaneSeen> after{mpe_seen(f, 62), mpe_seen(f, 63), mpe_seen(f, 64)};
		expect(undo()).to_equal(true);
		expect(std::vector<LaneSeen>{mpe_seen(f, 60), mpe_seen(f, 61), mpe_seen(f, 62)}).to_equal(before);
		expect(rows_of(f)).to_equal(rows);
		expect(redo()).to_equal(true);
		expect(std::vector<LaneSeen>{mpe_seen(f, 62), mpe_seen(f, 63), mpe_seen(f, 64)}).to_equal(after);
		expect(undo()).to_equal(true);
		expect(std::vector<LaneSeen>{mpe_seen(f, 60), mpe_seen(f, 61), mpe_seen(f, 62)}).to_equal(before);
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});
	it("gives a held note's MPE back for its next move, as before", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		note_at(f, 60, 0, 12);
		mpe_nodes(f, 60, {0, 6, 20});
		note_at(f, 62, 10, 6); // the destination's gap ends at 10: the node at 20 does not fit
		(void)mpe_lane(f, 62);
		actionLogger.deleteAllLogs();
		NoteRow* row = f.clip->getNoteRowForYNote(60);
		std::vector<deluge::edits::NoteMove> moves;
		moves.push_back({.from = *deluge::bridge::address_of(*f.clip, *row), .pos = 0, .to = project::PitchRow{.clip = project::ClipId{f.clip->id()}, .pitch = 62}, .length = 8, .expression = {}});
		deluge::edits::Context ctx{*f.song, f.song->project};
		deluge::edits::MoveNotes edit{{f.clip->id()}, std::move(moves)};
		expect(deluge::edits::apply(ctx, edit, deluge::edits::StepOpening{.type = ActionType::NOTE_EDIT, .addition = ActionAddition::NOT_ALLOWED})).to_equal(Error::NONE);
		expect(edit.take_expression(0).empty()).to_be_false();
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});
	it("holds a nudge's lanes as pairs of its step", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const project::ParamAddress lpf = synth_lane(f, {project::ParamSpace::ENGINE, classic::params::kLpfFrequency});
		(void)automate(*f.song, lpf, 0x10000000, 0x30000000);
		note_at(f, 60, 30, 6);
		note_at(f, 62, 0, 12);
		mpe_nodes(f, 60, {30, 33});
		actionLogger.deleteAllLogs();
		expect(nudge(f, 60, 30, 1)).to_equal(Error::NONE);
		expect(lane_pairs_in(actionLogger.firstAction[BEFORE])).not_().to_equal(0UZ);
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("refuses the undo of a nudge whose lane's clip offset changed behind it", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const project::ParamAddress lpf = synth_lane(f, {project::ParamSpace::ENGINE, classic::params::kLpfFrequency});
		(void)automate(*f.song, lpf, 0x10000000, 0x30000000);
		note_at(f, 60, 30, 6);
		actionLogger.deleteAllLogs();
		expect(nudge(f, 60, 30, 1)).to_equal(Error::NONE);
		const LaneSeen changed = offset_behind(*f.song, lpf);
		expect(undo()).to_equal(false);
		expect(seen(*f.song, lpf)).to_equal(changed);
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("refuses the undo of a nudge or an MPE move whose lane changed behind its record, and leaves the lane", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const project::ParamAddress lpf = synth_lane(f, {project::ParamSpace::ENGINE, classic::params::kLpfFrequency});
		(void)automate(*f.song, lpf, 0x10000000, 0x30000000);
		note_at(f, 60, 30, 6);
		note_at(f, 62, 0, 12);
		mpe_nodes(f, 60, {30, 33});
		actionLogger.deleteAllLogs();
		expect(nudge(f, 60, 30, 1)).to_equal(Error::NONE);
		project::DocAutoParam* lane = f.song->project.resolve_param(lpf, deluge::edits::recorder());
		expect(lane).not_().to_be_null();
		if (lane != nullptr) {
			{
				// A write the history holds no record of, as a slip would make it
				const project::LaneWriteScope scope{project::LaneWrite::Edit};
				std::ignore = lane->write_nodes().insertSorted(50);
			}
			const LaneSeen changed = seen(*f.song, lpf);
			expect(undo()).to_equal(false);
			expect(seen(*f.song, lpf)).to_equal(changed);
		}
		actionLogger.deleteAllLogs();
		expect(move_note(f, 60, 31, 62, std::nullopt)).to_equal(Error::NONE);
		project::DocAutoParam* moved = mpe_lane(f, 62);
		expect(moved).not_().to_be_null();
		if (moved != nullptr) {
			{
				const project::LaneWriteScope scope{project::LaneWrite::Edit};
				std::ignore = moved->write_nodes().insertSorted(60);
			}
			const LaneSeen changed = mpe_seen(f, 62);
			expect(undo()).to_equal(false);
			expect(mpe_seen(f, 62)).to_equal(changed);
		}
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});
});
// clang-format on

DELUGE_SPEC(lane_records_spec, lane_records)
