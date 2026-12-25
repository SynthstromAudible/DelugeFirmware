// A note edit's undo held as note-row pairs: a clear holds its row's pair and no copy of its own, an area clear's rows
// go back and forth, a kit row's presence stays with its drum through undo, the render writes a recording row a step
// holds with no allocation, and a multiply's notes go back by the step's row pairs.
#include "definitions_cxx.hpp"
#include "gui/ui/shell_host/clip_edits.h"
#include "gui/ui/ui.h"
#include "gui/views/session_root.h"
#include "memory/heaps.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/consequence/consequence.h"
#include "model/consequence/consequence_edit.h"
#include "model/edits/clear_clip.h"
#include "model/edits/clear_note_row.h"
#include "model/edits/edit.h"
#include "model/edits/multiply_clip.h"
#include "model/edits/nudge_note.h"
#include "model/edits/paste_note_row.h"
#include "model/edits/record_pairs.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/row_notes.h"
#include "model/model_stack.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "project/capture_stores.h"
#include "project/note_address.h"
#include "project/topology/ids.h"
#include "support/note_edit_rig.h"
#include "support/pattern_card.h"
#include "support/song_fixture.h"
#include "util/render_model_writes.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "model/action/step_owner.h"
#include "model/edits/add_note.h"
#include "model/edits/pad_notes.h"
#include "model/edits/record_note.h"
#include "model/edits/repeat_note_edit.h"
#include "playback/recording_pass.h"
#include "project/lane_write_scope.h"
#include "project/note_params.h"
#include "project/note_probability.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

using namespace deluge::ui::scenes;
namespace ne = deluge::ui::test::note_edit;
namespace project = deluge::project;

namespace {

constexpr int32_t kPitch = 60;

template <typename Notes>
std::vector<int32_t> keys_of(const Notes& notes) {
	std::vector<int32_t> keys;
	for (const Note& note : notes) {
		keys.push_back(note.pos);
	}
	return keys;
}

/// A synth song, current, whose clip holds notes at 0, 24 and 48 on kPitch and on kPitch + 2.
spec::SongFixture two_rows() {
	spec::SongFixture f = spec::make_synth_song();
	spec::make_current(f.song);
	for (const int32_t pitch : {kPitch, kPitch + 2}) {
		for (const int32_t pos : {0, 24, 48}) {
			spec::add_note(f.clip, pitch, pos, 12);
		}
	}
	return f;
}

project::NoteRowAddress address_at(InstrumentClip& clip, int32_t pitch = kPitch) {
	const NoteRow* row = clip.getNoteRowForYNote(pitch);
	return row != nullptr ? deluge::bridge::address_of(clip, *row).value_or(project::NoteRowAddress{})
	                      : project::NoteRowAddress{};
}

std::vector<int32_t> keys_at(InstrumentClip& clip, int32_t pitch = kPitch) {
	const NoteRow* row = clip.getNoteRowForYNote(pitch);
	return row != nullptr ? keys_of(row->notes()) : std::vector<int32_t>{};
}

Error apply_step(Song& song, deluge::edits::ReversibleEdit& edit, ActionType type) {
	deluge::edits::Context ctx{song, song.project};
	return deluge::edits::apply(ctx, edit,
	                            deluge::edits::StepOpening{.type = type, .addition = ActionAddition::NOT_ALLOWED});
}

bool undo() {
	return actionLogger.revert(BEFORE, false, false);
}

bool redo() {
	return actionLogger.revert(AFTER, false, false);
}

/// How many note-row pairs @p step's records hold.
std::size_t row_pairs_in(const Action* step) {
	std::size_t pairs = 0;
	for (const Consequence* c = step != nullptr ? step->firstConsequence : nullptr; c != nullptr; c = c->next) {
		if (c->type != Consequence::CONSEQUENCE_EDIT) {
			continue;
		}
		const auto* record =
		    dynamic_cast<const deluge::edits::RecordPairs*>(static_cast<const ConsequenceEdit*>(c)->inverse());
		if (record != nullptr) {
			pairs += record->pairs().of<project::NoteRowRecords>().size();
		}
	}
	return pairs;
}

/// How many note copies @p step holds of its own (a SetRowsNotes inverse).
std::size_t note_copies_in(const Action* step) {
	std::size_t copies = 0;
	for (const Consequence* c = step != nullptr ? step->firstConsequence : nullptr; c != nullptr; c = c->next) {
		if (c->type != Consequence::CONSEQUENCE_EDIT) {
			continue;
		}
		const deluge::edits::ReversibleEdit* inverse = static_cast<const ConsequenceEdit*>(c)->inverse();
		if (dynamic_cast<const deluge::edits::SetRowsNotes*>(inverse) != nullptr) {
			copies++;
		}
	}
	return copies;
}

/// The kit clip's row on pad row @p y, by its address.
project::NoteRowAddress kit_row_address(uint8_t y) {
	InstrumentClip* clip = getCurrentInstrumentClip();
	const NoteRow* row = clip->getNoteRowOnScreen(y, currentSong);
	return row != nullptr ? deluge::bridge::address_of(*clip, *row).value_or(project::NoteRowAddress{})
	                      : project::NoteRowAddress{};
}

/// The current clip's row whose id is @p id; null for none.
const NoteRow* row_with_id(project::NoteRowId id) {
	return getCurrentInstrumentClip()->find_row(id);
}

} // namespace

// clang-format off
describe note_row_undo("a note edit's undo held as note-row pairs", ${
	it("holds a clear's rows as pairs and no copy of its own", _ {
		spec::SongFixture f = two_rows();
		changeRootUI(&sessionView);
		actionLogger.deleteAllLogs();
		deluge::edits::ClearNoteRow edit{address_at(*f.clip), false, true};
		expect(apply_step(*f.song, edit, ActionType::CLIP_CLEAR)).to_equal(Error::NONE);
		const Action* step = actionLogger.firstAction[BEFORE];
		expect(row_pairs_in(step)).to_equal(1UZ);
		expect(note_copies_in(step)).to_equal(0UZ);
		expect(keys_at(*f.clip).empty()).to_be_true();
		expect(undo()).to_be_true();
		expect(keys_at(*f.clip)).to_equal(std::vector<int32_t>{0, 24, 48});
		expect(redo()).to_be_true();
		expect(keys_at(*f.clip).empty()).to_be_true();
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("takes an area clear's rows back and clears them again", _ {
		spec::SongFixture f = two_rows();
		changeRootUI(&sessionView);
		actionLogger.deleteAllLogs();
		deluge::edits::ClearArea edit{{f.clip->id()}, 12, 36};
		expect(apply_step(*f.song, edit, ActionType::CLIP_CLEAR)).to_equal(Error::NONE);
		const Action* step = actionLogger.firstAction[BEFORE];
		expect(row_pairs_in(step)).to_equal(2UZ);
		expect(note_copies_in(step)).to_equal(0UZ);
		expect(keys_at(*f.clip)).to_equal(std::vector<int32_t>{0, 48});
		expect(keys_at(*f.clip, kPitch + 2)).to_equal(std::vector<int32_t>{0, 48});
		expect(undo()).to_be_true();
		expect(keys_at(*f.clip)).to_equal(std::vector<int32_t>{0, 24, 48});
		expect(keys_at(*f.clip, kPitch + 2)).to_equal(std::vector<int32_t>{0, 24, 48});
		expect(redo()).to_be_true();
		expect(keys_at(*f.clip)).to_equal(std::vector<int32_t>{0, 48});
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("undoes a clear and the paste over it in one step, the paste's note where the clear took one", _ {
		spec::SongFixture f = two_rows();
		changeRootUI(&sessionView);
		actionLogger.deleteAllLogs();
		deluge::edits::ClearArea clear{{f.clip->id()}, 12, 36};
		expect(apply_step(*f.song, clear, ActionType::NOTES_PASTE)).to_equal(Error::NONE);
		Action* step = actionLogger.firstAction[BEFORE];
		const std::array<Note, 1> pasted{Note{.pos = 0, .length = 6, .velocity = 64}};
		deluge::edits::Context ctx{*f.song, f.song->project};
		deluge::edits::PasteNoteRow paste{address_at(*f.clip), pasted, 1.0F, 24, 36};
		expect(deluge::edits::apply(ctx, paste, step)).to_equal(Error::NONE);
		expect(keys_at(*f.clip)).to_equal(std::vector<int32_t>{0, 24, 48});
		expect(f.clip->getNoteRowForYNote(kPitch)->notes()[1].length).to_equal(6);
		expect(undo()).to_be_true();
		expect(keys_at(*f.clip)).to_equal(std::vector<int32_t>{0, 24, 48});
		expect(f.clip->getNoteRowForYNote(kPitch)->notes()[1].length).to_equal(12);
		expect(keys_at(*f.clip, kPitch + 2)).to_equal(std::vector<int32_t>{0, 24, 48});
		expect(redo()).to_be_true();
		expect(f.clip->getNoteRowForYNote(kPitch)->notes()[1].length).to_equal(6);
		expect(keys_at(*f.clip, kPitch + 2)).to_equal(std::vector<int32_t>{0, 48});
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("holds a placed note's row as a pair, and its undo drops the row it made", _ {
		spec::SongFixture f = two_rows();
		changeRootUI(&sessionView);
		actionLogger.deleteAllLogs();
		constexpr int16_t kMade = kPitch + 5;
		expect(f.clip->getNoteRowForYNote(kMade)).to_be_null();
		deluge::edits::PlaceNote place{project::PitchRow{.clip = project::ClipId{f.clip->id()}, .pitch = kMade}, 24, 12,
		                               24};
		expect(apply_step(*f.song, place, ActionType::NOTE_EDIT)).to_equal(Error::NONE);
		expect(place.made_row()).to_be_true();
		const Action* step = actionLogger.firstAction[BEFORE];
		expect(row_pairs_in(step)).to_equal(1UZ);
		expect(note_copies_in(step)).to_equal(0UZ);
		const std::optional<project::NoteRowId> made = f.clip->getNoteRowForYNote(kMade)->row_id();
		expect(undo()).to_be_true();
		expect(f.clip->getNoteRowForYNote(kMade)).to_be_null();
		expect(redo()).to_be_true();
		const NoteRow* again = f.clip->getNoteRowForYNote(kMade);
		expect(again).not_().to_be_null();
		if (again != nullptr) {
			expect(again->row_id()).to_equal(made);
			expect(keys_of(again->notes())).to_equal(std::vector<int32_t>{24});
		}
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("merges a run of repeat edits on one row into one pair holding the oldest notes", _ {
		spec::SongFixture f = two_rows();
		changeRootUI(&sessionView);
		actionLogger.deleteAllLogs();
		deluge::edits::Context ctx{*f.song, f.song->project};
		const deluge::edits::StepOpening opening{.type = ActionType::NOTE_REPEAT_EDIT,
		                                         .addition = ActionAddition::ALLOWED,
		                                         .join_same_scope_only = true};
		for (const int32_t count : {2, 3}) {
			deluge::edits::RepeatNoteEdit repeat{{.row = address_at(*f.clip), .pos = 0, .length = 24}, count};
			expect(deluge::edits::apply(ctx, repeat, opening)).to_equal(Error::NONE);
		}
		const Action* step = actionLogger.firstAction[BEFORE];
		expect(step).not_().to_be_null();
		if (step != nullptr) {
			expect(step->nextAction).to_be_null(); // the run's turns are one step
		}
		expect(row_pairs_in(step)).to_equal(1UZ);
		expect(note_copies_in(step)).to_equal(0UZ);
		expect(keys_at(*f.clip).size()).to_equal(5UZ);
		expect(undo()).to_be_true();
		expect(keys_at(*f.clip)).to_equal(std::vector<int32_t>{0, 24, 48});
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("undoes a gesture made during a take by its own note, after the take's undo", _ {
		spec::SongFixture f = two_rows();
		changeRootUI(&sessionView);
		actionLogger.deleteAllLogs();
		deluge::edits::Context ctx{*f.song, f.song->project};
		const project::NoteRowAddress address = address_at(*f.clip);
		const auto record = [&](int32_t pos) {
			deluge::edits::RecordNoteOn on{address, pos, 90, false};
			expect(deluge::edits::apply(ctx, on,
			                            deluge::edits::StepOpening{.type = ActionType::RECORD,
			                                                       .addition = ActionAddition::ALLOWED,
			                                                       .owner = StepOwner{deluge::playback::current_pass()}}))
			    .to_equal(Error::NONE);
		};
		record(15);
		// The gesture's step closes the take's to later notes: they go into a take step of their own, on top
		deluge::edits::PlaceNote place{address, 38, 4, 4};
		expect(apply_step(*f.song, place, ActionType::NOTE_EDIT)).to_equal(Error::NONE);
		record(63);
		const std::vector<int32_t> all{0, 15, 24, 38, 48, 63};
		expect(keys_at(*f.clip)).to_equal(all);
		expect(undo()).to_be_true();
		expect(keys_at(*f.clip)).to_equal(std::vector<int32_t>{0, 15, 24, 38, 48});
		expect(undo()).to_be_true();
		expect(keys_at(*f.clip)).to_equal(std::vector<int32_t>{0, 15, 24, 48});
		expect(undo()).to_be_true();
		expect(keys_at(*f.clip)).to_equal(std::vector<int32_t>{0, 24, 48});
		expect(redo()).to_be_true();
		expect(redo()).to_be_true();
		expect(redo()).to_be_true();
		expect(keys_at(*f.clip)).to_equal(all);
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("refuses a gesture's undo where its note changed since behind the step", _ {
		spec::SongFixture f = two_rows();
		changeRootUI(&sessionView);
		actionLogger.deleteAllLogs();
		deluge::edits::AddNote add{address_at(*f.clip), 36, 6, 90, project::kProbabilityValueCount, {}, 0};
		expect(apply_step(*f.song, add, ActionType::NOTE_EDIT)).to_equal(Error::NONE);
		NoteRow* row = f.clip->getNoteRowForYNote(kPitch);
		project::reset_unheld_record_edits();
		{
			// A write the history holds no record of, as a slip would make it
			const project::LaneWriteScope scope{project::LaneWrite::Edit};
			row->write_notes()[2].velocity = 40;
		}
		expect(project::unheld_record_edits()).to_equal(1U); // the audit sees the slip
		project::reset_unheld_record_edits();
		expect(undo()).to_be_false();
		expect(actionLogger.firstAction[BEFORE]).not_().to_be_null();
		expect(keys_at(*f.clip)).to_equal(std::vector<int32_t>{0, 24, 36, 48});
		expect(f.clip->getNoteRowForYNote(kPitch)->notes()[2].velocity).to_equal(40);
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("keeps a kit row's presence with its drum through undo", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin();
		const project::NoteRowAddress address = kit_row_address(2);
		const NoteRow* row = row_with_id(address.row);
		expect(row).not_().to_be_null();
		if (row == nullptr || row->notes().empty()) {
			return;
		}
		const std::vector<int32_t> keys = keys_of(row->notes());
		deluge::edits::NudgeNote nudge{address, keys.front(), 1, false, false};
		expect(apply_step(*currentSong, nudge, ActionType::NOTE_NUDGE)).to_equal(Error::NONE);
		expect(deluge::gui::shell_host::clip_edits().delete_kit_row(address)).to_be_true();
		expect(row_with_id(address.row)).to_be_null();
		expect(undo()).to_be_true();
		expect(row_with_id(address.row)).not_().to_be_null();
		expect(undo()).to_be_true();
		row = row_with_id(address.row);
		expect(row != nullptr ? keys_of(row->notes()) : std::vector<int32_t>{}).to_equal(keys);
	});

	it("lets the render write a recording row a step holds, with no allocation", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		changeRootUI(&sessionView);
		f.clip->setLoopLength(3072);
		std::vector<int32_t> kept;
		for (int32_t n = 0; n < 200; n++) {
			spec::add_note(f.clip, kPitch, n * 12, 1);
			kept.push_back(n * 12);
		}
		f.clip->setLoopLength(kept.back());
		kept.pop_back(); // the last note sits at the loop's end: the take's finish moves it out
		actionLogger.deleteAllLogs();
		alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, f.song, f.clip);
		expect(f.clip->beginLinearRecording(stack, 0)).to_equal(Error::NONE);
		deluge::edits::NudgeNote nudge{address_at(*f.clip), 1200, 1, false, false};
		expect(apply_step(*f.song, nudge, ActionType::NOTE_NUDGE)).to_equal(Error::NONE);
		kept[100] = 1201;
		const uint32_t allocations = deluge::render_model_allocations();
		deluge::memory::noteRenderBlock(true);
		f.clip->finishLinearRecording(stack, nullptr, 0);
		deluge::memory::noteRenderBlock(false);
		expect(deluge::render_model_allocations()).to_equal(allocations);
		expect(keys_at(*f.clip)).to_equal(kept);
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("undoes a multiply's notes by the step's row pairs", _ {
		spec::SongFixture f = two_rows();
		changeRootUI(&sessionView);
		f.clip->setLoopLength(96);
		actionLogger.deleteAllLogs();
		deluge::edits::MultiplyClip edit{{f.clip->id()}};
		expect(apply_step(*f.song, edit, ActionType::CLIP_MULTIPLY)).to_equal(Error::NONE);
		expect(keys_at(*f.clip)).to_equal(std::vector<int32_t>{0, 24, 48, 96, 120, 144});
		expect(row_pairs_in(actionLogger.firstAction[BEFORE])).to_equal(2UZ);
		expect(undo()).to_be_true();
		expect(keys_at(*f.clip)).to_equal(std::vector<int32_t>{0, 24, 48});
		expect(keys_at(*f.clip, kPitch + 2)).to_equal(std::vector<int32_t>{0, 24, 48});
		expect(redo()).to_be_true();
		expect(keys_at(*f.clip)).to_equal(std::vector<int32_t>{0, 24, 48, 96, 120, 144});
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});
});
// clang-format on

DELUGE_SPEC(note_row_undo_spec, note_row_undo)
