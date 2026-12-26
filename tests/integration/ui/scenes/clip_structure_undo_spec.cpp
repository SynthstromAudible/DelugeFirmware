#include "definitions_cxx.hpp"
#include "gui/ui/shell_host/host_ports.h"
#include "gui/ui/ui.h"
#include "gui/views/session_root.h"
#include "instruments/classic/params.h"
#include "memory/heaps.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/channel/recording_changes.h"
#include "model/clip/audio_clip.h"
#include "model/clip/instrument_clip.h"
#include "model/consequence/consequence.h"
#include "model/consequence/consequence_edit.h"
#include "model/edits/clip_length.h"
#include "model/edits/edit.h"
#include "model/edits/record_pairs.h"
#include "model/edits/record_states.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/set_param_value.h"
#include "model/note/note_row.h"
#include "model/song/song.h"
#include "processing/sound/sound_drum.h"
#include "project/capture_stores.h"
#include "project/clip_address.h"
#include "project/lane_write_scope.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/topology/ids.h"
#include "project/while_recording.h"
#include "storage/flash_storage.h"
#include "support/pattern_card.h"
#include "support/song_fixture.h"
#include "support/spec_main.h"

import std.compat;

using namespace deluge::ui::scenes;
namespace project = deluge::project;

namespace {

/// The record pairs among @p step's records.
std::vector<const deluge::edits::RecordPairs*> pairs_in(const Action* step) {
	std::vector<const deluge::edits::RecordPairs*> found;
	for (const Consequence* c = step != nullptr ? step->firstConsequence : nullptr; c != nullptr; c = c->next) {
		if (c->type != Consequence::CONSEQUENCE_EDIT) {
			continue;
		}
		if (const auto* record =
		        dynamic_cast<const deluge::edits::RecordPairs*>(static_cast<const ConsequenceEdit*>(c)->inverse())) {
			found.push_back(record);
		}
	}
	return found;
}

/// How many pairs of store @p S @p step's records hold.
template <class S>
std::size_t pairs_count(const Action* step) {
	std::size_t count = 0;
	for (const auto* record : pairs_in(step)) {
		count += record->pairs().of<S>().size();
	}
	return count;
}

/// How many of @p step's records are inverses that are not record pairs: an Edit's own undo.
std::size_t own_inverses(const Action* step) {
	std::size_t count = 0;
	for (const Consequence* c = step != nullptr ? step->firstConsequence : nullptr; c != nullptr; c = c->next) {
		if (c->type != Consequence::CONSEQUENCE_EDIT) {
			continue;
		}
		const deluge::edits::ReversibleEdit* inverse = static_cast<const ConsequenceEdit*>(c)->inverse();
		if (inverse != nullptr && inverse->merge_key() != deluge::edits::MergeKey::RECORD_PAIRS) {
			count++;
		}
	}
	return count;
}

bool undo() {
	return actionLogger.revert(BEFORE, false, false);
}

bool redo() {
	return actionLogger.revert(AFTER, false, false);
}

/// @return The steps the history holds to undo.
std::size_t steps() {
	std::size_t count = 0;
	for (const Action* step = actionLogger.firstAction[BEFORE]; step != nullptr; step = step->nextAction) {
		count++;
	}
	return count;
}

/// @return How many notes @p clip's row for @p y holds; 0 for no row.
std::size_t notes_at(InstrumentClip& clip, int32_t y) {
	NoteRow* row = clip.getNoteRowForYNote(y);
	return row != nullptr ? row->notes().size() : 0;
}

/// Sets @p clip's length as the clip-length gesture does, a turn of its run.
Error set_length(Song& song, Clip& clip, uint32_t length) {
	deluge::edits::Context ctx{song, song.project};
	deluge::edits::SetClipLength edit{{clip.id()}, length};
	return deluge::edits::apply_clip_length(ctx, edit, project::ClipId{clip.id()}, length);
}

/// A user's clip colour nudge, its own step.
bool recolour(const Clip& clip, int32_t by) {
	return deluge::gui::shell_host::host_ports().clip_writes->recolour_clip(project::ClipAddress{.clip_id = clip.id()},
	                                                                        by);
}

/// Automates @p address with a node at 0 and one at @p late, outside any step.
bool automate(Song& song, const project::ParamAddress& address, int32_t late) {
	deluge::edits::Context ctx{song, song.project};
	deluge::edits::SetParamValue first{address, 0x10000000, project::WhileRecording::Record, 0, 6};
	deluge::edits::SetParamValue second{address, 0x30000000, project::WhileRecording::Record, late, 6};
	const bool written =
	    deluge::edits::apply(ctx, first) == Error::NONE && deluge::edits::apply(ctx, second) == Error::NONE;
	actionLogger.deleteAllLogs();
	return written;
}

/// @return How many nodes the lane at @p address holds.
std::size_t lane_nodes(Song& song, const project::ParamAddress& address) {
	const project::DocAutoParam* lane = song.project.resolveParam(address);
	return lane != nullptr ? lane->nodes().size() : 0;
}

/// @return The positions of the nodes of the lane at @p address.
std::vector<int32_t> node_positions(Song& song, const project::ParamAddress& address) {
	std::vector<int32_t> positions;
	if (const project::DocAutoParam* lane = song.project.resolveParam(address); lane != nullptr) {
		for (const auto& node : lane->nodes()) {
			positions.push_back(node.pos);
		}
	}
	return positions;
}

/// A user's shift of @p clip's contents by @p amount, as the shift gesture writes it.
bool shift(const Clip& clip, int32_t amount) {
	return deluge::gui::shell_host::host_ports().clip_writes->shift_clip_horizontally(
	    project::ClipAddress{.clip_id = clip.id()}, amount);
}

/// @return The position of the note at @p index on @p clip's row for @p y; -1 for none.
int32_t note_pos(InstrumentClip& clip, int32_t y, std::size_t index) {
	NoteRow* row = clip.getNoteRowForYNote(y);
	return row != nullptr && index < row->notes().size() ? row->notes()[index].pos : -1;
}

/// @return The position of the node at @p index of the lane at @p address; -1 for none.
int32_t node_pos(Song& song, const project::ParamAddress& address, std::size_t index) {
	const project::DocAutoParam* lane = song.project.resolveParam(address);
	return lane != nullptr && index < lane->nodes().size() ? lane->nodes()[index].pos : -1;
}

/// A song made current with the session view up and no history: torn down in reverse.
template <class Fixture>
struct Rig {
	Fixture f;
	Song* saved = currentSong;
	explicit Rig(Fixture fixture) : f{std::move(fixture)} {
		spec::make_current(f.song);
		changeRootUI(&sessionView);
		deluge::channel::forget_recording_changes_of(*f.song);
		actionLogger.deleteAllLogs();
	}
	~Rig() {
		actionLogger.deleteAllLogs();
		nullifyUIs();
		spec::make_current(saved);
	}
	Rig(const Rig&) = delete;
	Rig& operator=(const Rig&) = delete;
	Rig(Rig&&) = delete;
	Rig& operator=(Rig&&) = delete;
};

/// A synth clip with a note in its last quarter and one at its start.
struct SynthRig : Rig<spec::SongFixture> {
	int32_t length;
	SynthRig() : Rig{spec::make_synth_song()}, length{f.clip->loopLength()} {
		const project::LaneWriteScope seed{project::LaneWrite::Fresh}; // the spec's seed
		spec::add_note(f.clip, 60, 0, 12);
		spec::add_note(f.clip, 60, length * 3 / 4, 12);
	}
};

} // namespace

// clang-format off
describe clip_structure_undo("a clip's length, shift and note moves undone by the step's pairs", ${
	it("holds a shortening's rows, length and lanes as the step's pairs", _ {
		SynthRig r;
		const project::ParamAddress lpf = project::ParamAddress::of(project::OwnerId::instrument(*r.f.instrument->id()), {project::ParamSpace::ENGINE, deluge::instruments::classic::param::kLpfFrequency}, r.f.clip->id());
		expect(automate(*r.f.song, lpf, r.length * 3 / 4)).to_be_true();
		expect(set_length(*r.f.song, *r.f.clip, r.length / 2)).to_equal(Error::NONE);
		const Action* step = actionLogger.firstAction[BEFORE];
		expect(pairs_count<project::NoteRowRecords>(step)).to_equal(1UZ);
		expect(pairs_count<project::ClipFieldRecords>(step)).to_equal(1UZ);
		expect(pairs_count<project::ParamLaneRecords>(step)).to_equal(1UZ);
		expect(own_inverses(step)).to_equal(0UZ);
	});

	it("undoes a shortening past an older step of the same clip", _ {
		SynthRig r;
		const int16_t colour = r.f.clip->colourOffset();
		expect(recolour(*r.f.clip, 2)).to_be_true();
		expect(set_length(*r.f.song, *r.f.clip, r.length / 2)).to_equal(Error::NONE);
		expect(notes_at(*r.f.clip, 60)).to_equal(1UZ);
		expect(undo()).to_be_true();
		expect(undo()).to_be_true();
		expect(notes_at(*r.f.clip, 60)).to_equal(2UZ);
		expect(r.f.clip->loopLength()).to_equal(r.length);
		expect(r.f.clip->colourOffset()).to_equal(colour);
	});

	it("resumes a shortening run when the clip is lengthened, and undoes to before both", _ {
		SynthRig r;
		const project::ParamAddress lpf = project::ParamAddress::of(project::OwnerId::instrument(*r.f.instrument->id()), {project::ParamSpace::ENGINE, deluge::instruments::classic::param::kLpfFrequency}, r.f.clip->id());
		expect(automate(*r.f.song, lpf, r.length * 3 / 4)).to_be_true();
		const std::vector<int32_t> nodes = node_positions(*r.f.song, lpf);
		expect(set_length(*r.f.song, *r.f.clip, r.length / 2)).to_equal(Error::NONE);
		expect(node_positions(*r.f.song, lpf)).not_().to_equal(nodes); // the late node trimmed
		expect(set_length(*r.f.song, *r.f.clip, r.length * 3 / 2)).to_equal(Error::NONE);
		expect(notes_at(*r.f.clip, 60)).to_equal(2UZ); // the shortening's trim came back with its undo
		expect(node_positions(*r.f.song, lpf)).to_equal(nodes); // and its trimmed node
		expect(r.f.clip->loopLength()).to_equal(r.length * 3 / 2);
		expect(steps()).to_equal(1UZ);
		expect(undo()).to_be_true();
		expect(r.f.clip->loopLength()).to_equal(r.length);
		expect(notes_at(*r.f.clip, 60)).to_equal(2UZ);
		expect(node_positions(*r.f.song, lpf)).to_equal(nodes);
	});

	it("undoes a kit clip's shortening, its rows' own lengths with it", _ {
		Rig<spec::SongFixture> r{spec::make_kit_song()};
		SoundDrum* drum = spec::add_drum<SoundDrum>(r.f);
		expect(drum).not_().to_be_null();
		if (drum == nullptr) {
			return;
		}
		const int32_t length = r.f.clip->loopLength();
		int32_t index = 0;
		NoteRow* row = r.f.clip->getNoteRowForDrum(drum, &index);
		expect(row).not_().to_be_null();
		if (row == nullptr) {
			return;
		}
		{
			const project::LaneWriteScope seed{project::LaneWrite::Fresh}; // the spec's seed
			spec::add_drum_note(r.f.clip, drum, 0, 6);
			row->setLoopLengthIfIndependent(length / 2);
		}
		const auto rows = std::ssize(r.f.clip->noteRows);
		actionLogger.deleteAllLogs();
		expect(set_length(*r.f.song, *r.f.clip, length / 2)).to_equal(Error::NONE);
		expect(row->loopLengthIfIndependent()).to_equal(0);
		expect(own_inverses(actionLogger.firstAction[BEFORE])).to_equal(0UZ);
		expect(undo()).to_be_true();
		expect(r.f.clip->loopLength()).to_equal(length);
		expect(std::ssize(r.f.clip->noteRows)).to_equal(rows);
		expect(r.f.clip->getNoteRowForDrum(drum, &index)->loopLengthIfIndependent()).to_equal(length / 2);
		expect(r.f.clip->getNoteRowForDrum(drum, &index)->notes().size()).to_equal(1UZ);
	});

	it("undoes an audio clip's marker move and length as one step", _ {
		Rig<spec::AudioSongFixture> r{spec::make_audio_clip_song()};
		const uint32_t length = r.f.clip->loopLength();
		{
			const project::LaneWriteScope seed{project::LaneWrite::Fresh}; // the spec's seed
			r.f.clip->setSampleEndPos(1000);
		}
		actionLogger.deleteAllLogs();
		deluge::edits::Context ctx{*r.f.song, r.f.song->project};
		deluge::edits::SetAudioClipLength shorter{project::ClipAddress{r.f.clip->id()}, length / 2, deluge::edits::AudioMarker{.which = deluge::edits::AudioMarker::Which::END, .pos = 500}};
		expect(deluge::edits::apply_clip_length(ctx, shorter, project::ClipId{r.f.clip->id()}, length / 2)).to_equal(Error::NONE);
		expect(own_inverses(actionLogger.firstAction[BEFORE])).to_equal(0UZ);
		expect(undo()).to_be_true();
		expect(r.f.clip->loopLength()).to_equal(length);
		expect(r.f.clip->sampleHolder.endPos).to_equal(uint64_t{1000});
		expect(redo()).to_be_true();
		expect(r.f.clip->loopLength()).to_equal(length / 2);
		expect(r.f.clip->sampleHolder.endPos).to_equal(uint64_t{500});
	});

	it("undoes a recording's own trim in the take's step", _ {
		SynthRig r;
		deluge::edits::Context ctx{*r.f.song, r.f.song->project};
		expect(deluge::edits::set_recorded_length(ctx, project::ClipId{r.f.clip->id()}, r.length / 2)).to_equal(Error::NONE);
		expect(notes_at(*r.f.clip, 60)).to_equal(1UZ);
		expect(own_inverses(actionLogger.firstAction[BEFORE])).to_equal(0UZ);
		expect(undo()).to_be_true();
		expect(r.f.clip->loopLength()).to_equal(r.length);
		expect(notes_at(*r.f.clip, 60)).to_equal(2UZ);
	});

	it("refuses a take's length state for a clip that has gone, before the step changes anything", _ {
		SynthRig r;
		deluge::edits::Context ctx{*r.f.song, r.f.song->project};
		deluge::edits::RecordStates states;
		ctx.record_states = &states;
		const deluge::edits::Inverse gone = deluge::edits::make_inverse<deluge::edits::ClipLengthState>(project::ClipId{0x7fff0000}, 96);
		expect(gone->refusal(ctx)).to_equal(Error::BUG);
		const deluge::edits::Inverse here = deluge::edits::make_inverse<deluge::edits::ClipLengthState>(project::ClipId{r.f.clip->id()}, 96);
		expect(here->refusal(ctx)).to_equal(Error::NONE);
	});

	it("undoes a run of shifts as one step past an older step of the same clip", _ {
		SynthRig r;
		const project::ParamAddress lpf = project::ParamAddress::of(project::OwnerId::instrument(*r.f.instrument->id()), {project::ParamSpace::ENGINE, deluge::instruments::classic::param::kLpfFrequency}, r.f.clip->id());
		expect(automate(*r.f.song, lpf, r.length / 2)).to_be_true();
		const int32_t node = node_pos(*r.f.song, lpf, 1);
		const int16_t colour = r.f.clip->colourOffset();
		const bool automation_moves = !FlashStorage::automationShift;
		expect(recolour(*r.f.clip, 2)).to_be_true();
		expect(shift(*r.f.clip, 3)).to_be_true();
		expect(shift(*r.f.clip, 3)).to_be_true();
		expect(shift(*r.f.clip, 3)).to_be_true();
		expect(steps()).to_equal(2UZ);
		expect(note_pos(*r.f.clip, 60, 0)).to_equal(9);
		expect(node_pos(*r.f.song, lpf, 1)).to_equal(automation_moves ? node + 9 : node);
		expect(undo()).to_be_true();
		expect(note_pos(*r.f.clip, 60, 0)).to_equal(0);
		expect(note_pos(*r.f.clip, 60, 1)).to_equal(r.length * 3 / 4);
		expect(node_pos(*r.f.song, lpf, 1)).to_equal(node);
		expect(r.f.clip->colourOffset()).not_().to_equal(colour);
		expect(undo()).to_be_true();
		expect(r.f.clip->colourOffset()).to_equal(colour);
		expect(redo()).to_be_true();
		expect(redo()).to_be_true();
		expect(note_pos(*r.f.clip, 60, 0)).to_equal(9);
	});

	it("keeps a shift run's step when the run comes back to where it began", _ {
		SynthRig r;
		expect(shift(*r.f.clip, 1)).to_be_true();
		expect(shift(*r.f.clip, -1)).to_be_true();
		expect(steps()).to_equal(1UZ);
		expect(undo()).to_be_true();
		expect(note_pos(*r.f.clip, 60, 0)).to_equal(0);
		expect(note_pos(*r.f.clip, 60, 1)).to_equal(r.length * 3 / 4);
	});

	it("holds a shift's rows as pairs, not an amount", _ {
		SynthRig r;
		expect(shift(*r.f.clip, 3)).to_be_true();
		const Action* step = actionLogger.firstAction[BEFORE];
		expect(pairs_count<project::NoteRowRecords>(step)).to_equal(1UZ);
		expect(own_inverses(step)).to_equal(0UZ);
	});

	it("undoes a take's extend, and redoes it with what the undo trimmed", _ {
		SynthRig r;
		deluge::memory::noteRenderBlock(true);
		r.f.clip->setLoopLength(r.length * 2); // a take's extend, as Clip::posReachedEnd makes it
		deluge::channel::note_recording_change({.kind = deluge::channel::RecordingChange::Kind::CLIP_EXTENDED, .clip = project::ClipId{r.f.clip->id()}, .old_length = static_cast<uint32_t>(r.length)});
		deluge::memory::noteRenderBlock(false);
		deluge::channel::record_recording_changes(*r.f.song); // the drain files the take's step
		{
			const project::LaneWriteScope seed{project::LaneWrite::Fresh}; // a note the take wrote past the old end
			spec::add_note(r.f.clip, 60, r.length + 12, 12);
		}
		expect(undo()).to_be_true();
		expect(r.f.clip->loopLength()).to_equal(r.length);
		expect(notes_at(*r.f.clip, 60)).to_equal(2UZ);
		expect(redo()).to_be_true();
		expect(r.f.clip->loopLength()).to_equal(r.length * 2);
		expect(notes_at(*r.f.clip, 60)).to_equal(3UZ);
	});
});
// clang-format on

DELUGE_SPEC(clip_structure_undo_spec, clip_structure_undo)
