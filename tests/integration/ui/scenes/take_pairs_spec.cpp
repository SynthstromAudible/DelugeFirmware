// A take's frames in its pass's step: a frame's pair folds into the step's pair only when the record is where that
// pair left it, so a write between that no step holds gets a record of its own, and undo leaves it standing.
#include "app/hosts.h"
#include "definitions_cxx.hpp"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/action/step_owner.h"
#include "model/channel/recording_changes.h"
#include "model/clip/instrument_clip.h"
#include "model/consequence/consequence.h"
#include "model/consequence/consequence_edit.h"
#include "model/edits/record_pairs.h"
#include "model/edits/recording.h"
#include "model/edits/reversible_edit.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "playback/recording_pass.h"
#include "project/capture_stores.h"
#include "project/lane_write_scope.h"
#include "support/pattern_card.h"
#include "support/song_fixture.h"
#include "ui/scenes/root_kinds.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

import std.compat;
import deluge.project.transaction;

using namespace deluge::ui::scenes;
namespace project = deluge::project;
using deluge::edits::FoldRule;

namespace {

constexpr int32_t kPitch = 60;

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

/// How many of @p step's records hold a note row pair.
std::size_t row_records(const Action* step) {
	return static_cast<std::size_t>(std::ranges::count_if(pairs_in(step), [](const auto* record) {
		return !record->pairs().template of<project::NoteRowRecords>().empty();
	}));
}

std::vector<int32_t> positions(InstrumentClip& clip) {
	std::vector<int32_t> found;
	if (NoteRow* row = clip.getNoteRowForYNote(kPitch); row != nullptr) {
		for (const Note& note : row->notes()) {
			found.push_back(note.pos);
		}
	}
	return found;
}

/// Adds a note at @p pos on kPitch in a frame of the take's, recorded into @p step by @p rule.
void take_frame(Song& song, InstrumentClip& clip, Action& step, int32_t pos, FoldRule rule) {
	deluge::project::Transaction transaction{song.project};
	const deluge::edits::RecordInto recording{transaction};
	{
		const project::DefaultWriteScope scope{project::LaneWrite::Edit};
		spec::add_note(&clip, kPitch, pos, 6);
	}
	deluge::edits::record_pairs(step, song, transaction.take(), std::nullopt, rule);
}

/// A write no step holds (a seed, a clone's), on kPitch.
void unheld_write(InstrumentClip& clip, auto&& write) {
	const project::LaneWriteScope scope{project::LaneWrite::Fresh};
	write(*clip.getNoteRowForYNote(kPitch));
}

struct TakeRig {
	spec::SongFixture f = spec::make_synth_song();
	Song* saved = currentSong;
	Action* step = nullptr;
	TakeRig() {
		spec::make_current(f.song);
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
		actionLogger.deleteAllLogs();
		{
			const project::LaneWriteScope seed{project::LaneWrite::Fresh}; // the row the take records on
			spec::add_note(f.clip, kPitch, 72, 6);
		}
		step = actionLogger.step_for(ActionType::RECORD, StepOwner{deluge::playback::current_pass()});
	}
	~TakeRig() {
		actionLogger.deleteAllLogs();
		deluge::app::take_down_uis();
		spec::make_current(saved);
	}
	TakeRig(const TakeRig&) = delete;
	TakeRig& operator=(const TakeRig&) = delete;
	TakeRig(TakeRig&&) = delete;
	TakeRig& operator=(TakeRig&&) = delete;
};

bool undo() {
	return actionLogger.revert(BEFORE, false, false);
}

} // namespace

// clang-format off
describe take_pairs("a take's frames folded into its step", ${
	it("folds a frame into the step's pair when nothing changed the row between", _ {
		TakeRig r;
		take_frame(*r.f.song, *r.f.clip, *r.step, 0, FoldRule::Continues);
		take_frame(*r.f.song, *r.f.clip, *r.step, 24, FoldRule::Continues);
		expect(row_records(r.step)).to_equal(1UZ);
		expect(undo()).to_be_true();
		expect(positions(*r.f.clip)).to_equal(std::vector<int32_t>{72});
	});

	it("keeps a frame's pair of its own where a write between changed the row", _ {
		TakeRig r;
		take_frame(*r.f.song, *r.f.clip, *r.step, 0, FoldRule::Continues);
		unheld_write(*r.f.clip, [&](NoteRow&) { spec::add_note(r.f.clip, kPitch, 48, 6); });
		take_frame(*r.f.song, *r.f.clip, *r.step, 24, FoldRule::Continues);
		expect(row_records(r.step)).to_equal(2UZ);
		expect(undo()).to_be_true();
		expect(positions(*r.f.clip)).to_equal(std::vector<int32_t>{48, 72});
	});

	it("folds over a write and its write back", _ {
		TakeRig r;
		take_frame(*r.f.song, *r.f.clip, *r.step, 0, FoldRule::Continues);
		unheld_write(*r.f.clip, [&](NoteRow&) { spec::add_note(r.f.clip, kPitch, 48, 6); });
		unheld_write(*r.f.clip, [&](NoteRow& row) { auto& notes = row.write_notes(); notes.erase(notes.begin() + 1, notes.begin() + 2); });
		take_frame(*r.f.song, *r.f.clip, *r.step, 24, FoldRule::Continues);
		expect(row_records(r.step)).to_equal(1UZ);
		expect(undo()).to_be_true();
		expect(positions(*r.f.clip)).to_equal(std::vector<int32_t>{72});
	});

	it("folds every frame with the gestures' rule", _ {
		TakeRig r;
		take_frame(*r.f.song, *r.f.clip, *r.step, 0, FoldRule::Always);
		unheld_write(*r.f.clip, [&](NoteRow&) { spec::add_note(r.f.clip, kPitch, 48, 6); });
		take_frame(*r.f.song, *r.f.clip, *r.step, 24, FoldRule::Always);
		expect(row_records(r.step)).to_equal(1UZ);
	});
});
// clang-format on

DELUGE_SPEC(take_pairs_spec, take_pairs)
