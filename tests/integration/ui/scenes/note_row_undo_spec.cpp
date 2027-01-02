// A note edit's undo held as note-row pairs: a clear holds its row's pair and no copy of its own, an area clear's rows
// go back and forth, a kit row's presence stays with its drum through undo, the render writes a recording row a step
// holds with no allocation, and a multiply's notes go back by the step's row pairs.
#include "app/hosts.h"
#include "definitions_cxx.hpp"
#include "memory/heaps.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/channel/recording_changes.h"
#include "model/clip/instrument_clip.h"
#include "model/consequence/consequence.h"
#include "model/consequence/consequence_edit.h"
#include "model/edits/change_scale.h"
#include "model/edits/clear_clip.h"
#include "model/edits/clear_note_row.h"
#include "model/edits/edit.h"
#include "model/edits/multiply_clip.h"
#include "model/edits/note_params.h"
#include "model/edits/nudge_note.h"
#include "model/edits/paste_note_row.h"
#include "model/edits/record_pairs.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/row_notes.h"
#include "model/edits/scale_change_request.h"
#include "model/model_stack.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "modulation/params/param_set.h"
#include "ports/clip_edits.h"
#include "ports/clip_rows.h"
#include "project/capture_stores.h"
#include "project/clip_address.h"
#include "project/note_address.h"
#include "project/topology/ids.h"
#include "support/live_notes.h"
#include "support/note_edit_rig.h"
#include "support/pattern_card.h"
#include "support/song_fixture.h"
#include "ui/scenes/bind/ports/clip_rows.h"
#include "ui/scenes/root_kinds.h"
#include "util/render_model_writes.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "model/edits/add_note.h"
#include "model/edits/pad_notes.h"
#include "model/edits/record_note.h"
#include "model/edits/recording.h"
#include "model/edits/repeat_note_edit.h"
#include "project/lane_write_scope.h"
#include "project/note_params.h"
#include "project/note_probability.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.project.transaction;

using namespace deluge::ui::scenes;
namespace ne = deluge::ui::test::note_edit;
namespace project = deluge::project;

namespace {

/// @return The node positions of the first expression lane of @p row; empty for a row with no set.
std::vector<int32_t> lane_positions(NoteRow& row) {
	std::vector<int32_t> out;
	if (ExpressionParamSet* set = row.params().getExpressionParamSet()) {
		for (const auto& node : set->docForParam(0)->nodes()) {
			out.push_back(node.pos);
		}
	}
	return out;
}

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

/// The kit clip's row on pad row @p y, by its address.
project::NoteRowAddress kit_row_address(uint8_t y) {
	InstrumentClip* clip = getCurrentInstrumentClip();
	const NoteRow* row = clip->getNoteRowOnScreen(y, currentSong);
	return row != nullptr ? deluge::bridge::address_of(*clip, *row).value_or(project::NoteRowAddress{})
	                      : project::NoteRowAddress{};
}

/// The current clip's row ids, in its order.
std::vector<uint32_t> row_order() {
	std::vector<uint32_t> order;
	for (const NoteRow& row : getCurrentInstrumentClip()->noteRows) {
		order.push_back(std::to_underlying(row.row_id().value_or(project::NoteRowId{})));
	}
	return order;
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
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
		actionLogger.deleteAllLogs();
		deluge::edits::ClearNoteRow edit{address_at(*f.clip), false, true};
		expect(apply_step(*f.song, edit, ActionType::CLIP_CLEAR)).to_equal(Error::NONE);
		const Action* step = actionLogger.firstAction[BEFORE];
		expect(row_pairs_in(step)).to_equal(1UZ);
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
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
		actionLogger.deleteAllLogs();
		deluge::edits::ClearArea edit{{f.clip->id()}, 12, 36};
		expect(apply_step(*f.song, edit, ActionType::CLIP_CLEAR)).to_equal(Error::NONE);
		const Action* step = actionLogger.firstAction[BEFORE];
		expect(row_pairs_in(step)).to_equal(2UZ);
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
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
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
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
		actionLogger.deleteAllLogs();
		constexpr int16_t kMade = kPitch + 5;
		expect(f.clip->getNoteRowForYNote(kMade)).to_be_null();
		deluge::edits::PlaceNote place{project::PitchRow{.clip = project::ClipId{f.clip->id()}, .pitch = kMade}, 24, 12,
		                               24};
		expect(apply_step(*f.song, place, ActionType::NOTE_EDIT)).to_equal(Error::NONE);
		expect(place.made_row()).to_be_true();
		const Action* step = actionLogger.firstAction[BEFORE];
		expect(row_pairs_in(step)).to_equal(1UZ);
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
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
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
		expect(keys_at(*f.clip).size()).to_equal(5UZ);
		expect(undo()).to_be_true();
		expect(keys_at(*f.clip)).to_equal(std::vector<int32_t>{0, 24, 48});
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("undoes a gesture made during a take by its own note, after the take's undo", _ {
		spec::SongFixture f = two_rows();
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
		actionLogger.deleteAllLogs();
		deluge::edits::Context ctx{*f.song, f.song->project};
		const project::NoteRowAddress address = address_at(*f.clip);
		const auto record = [&](int32_t pos) { expect(spec::record_live_note(*f.song, *f.clip, kPitch, pos)).not_().to_equal(0); };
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
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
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

	it("undoes a row's defaults and notes as one pair", _ {
		spec::SongFixture f = two_rows();
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
		actionLogger.deleteAllLogs();
		NoteRow* row = f.clip->getNoteRowForYNote(kPitch);
		const uint8_t default_before = row->note_defaults().probability;
		const uint8_t note_before = row->notes()[0].probability;
		deluge::edits::Context ctx{*f.song, f.song->project};
		const deluge::edits::StepOpening held{.type = ActionType::NOTE_EDIT, .addition = ActionAddition::ALLOWED};
		for (int turn = 0; turn < 2; turn++) {
			deluge::edits::SetRowParams edit{address_at(*f.clip), {.param = project::RowParam::PROBABILITY, .offset = -2}};
			expect(deluge::edits::apply(ctx, edit, held)).to_equal(Error::NONE);
		}
		const Action* step = actionLogger.firstAction[BEFORE];
		expect(step).not_().to_be_null();
		if (step != nullptr) {
			expect(step->nextAction).to_be_null(); // the held turns are one step
		}
		expect(row_pairs_in(step)).to_equal(1UZ);
		row = f.clip->getNoteRowForYNote(kPitch);
		const uint8_t turned = row->note_defaults().probability;
		expect(turned).not_().to_equal(default_before);
		expect(row->notes()[0].probability).to_equal(turned);
		expect(undo()).to_be_true();
		row = f.clip->getNoteRowForYNote(kPitch);
		expect(row->note_defaults().probability).to_equal(default_before);
		expect(row->notes()[0].probability).to_equal(note_before);
		expect(redo()).to_be_true();
		row = f.clip->getNoteRowForYNote(kPitch);
		expect(row->note_defaults().probability).to_equal(turned);
		expect(row->notes()[0].probability).to_equal(turned);

		// A pitch's turn makes its row: undo drops it, redo makes it again with the turned default
		actionLogger.deleteAllLogs();
		constexpr int16_t kEmpty = kPitch + 5;
		deluge::edits::SetRowParams make{project::PitchRow{.clip = project::ClipId{f.clip->id()}, .pitch = kEmpty},
		                                 {.param = project::RowParam::PROBABILITY, .offset = -1}};
		expect(deluge::edits::apply(ctx, make, held)).to_equal(Error::NONE);
		const NoteRow* made = f.clip->getNoteRowForYNote(kEmpty);
		expect(made).not_().to_be_null();
		const uint8_t made_turned = made != nullptr ? made->note_defaults().probability : 0;
		expect(undo()).to_be_true();
		expect(f.clip->getNoteRowForYNote(kEmpty)).to_be_null();
		expect(redo()).to_be_true();
		made = f.clip->getNoteRowForYNote(kEmpty);
		expect(made).not_().to_be_null();
		if (made != nullptr) {
			expect(made->note_defaults().probability).to_equal(made_turned);
		}
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("undoes a scale change's rows, made and dropped, under their ids", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
		f.clip->set_in_scale_mode(true);
		spec::add_note(f.clip, 65, 0, 12);
		spec::add_note(f.clip, 65, 48, 12);
		spec::add_note(f.clip, 66, 24, 12);
		const project::NoteRowId low = address_at(*f.clip, 65).row;
		const project::NoteRowId high = address_at(*f.clip, 66).row;
		// The rows' expression sets, each with an automated lane: the one a merge takes away comes back, made again
		// from its lanes' pairs (a set holds nothing but its lanes)
		std::array<std::vector<int32_t>, 2> lanes{};
		for (std::size_t i = 0; i < 2; i++) {
			NoteRow* row = f.clip->find_row(i == 0 ? low : high);
			ExpressionParamSet* set = row != nullptr ? row->params().getOrCreateExpressionParamSet() : nullptr;
			expect(set).not_().to_be_null();
			if (set != nullptr) {
				{
					const project::LaneWriteScope fresh{project::LaneWrite::Fresh};
					auto& nodes = set->docForParam(0)->write_nodes();
					const int32_t pos = static_cast<int32_t>(i + 1) * 12;
					if (const auto at = nodes.insertSorted(pos)) {
						nodes[*at].pos = pos;
						nodes[*at].set_offset(int64_t{1} << 24);
					}
				}
				set->refreshAutomationFlags(*row->params().getExpressionParamSetSummary()); // as a write flags it
				lanes[i] = lane_positions(*row);
			}
		}
		const auto row_state = [&](project::NoteRowId id) {
			const NoteRow* row = f.clip->find_row(id);
			return row != nullptr ? std::pair{static_cast<int32_t>(row->y()), keys_of(row->notes())}
			                      : std::pair{-1, std::vector<int32_t>{}};
		};
		actionLogger.deleteAllLogs();
		const auto low_before = row_state(low);
		const auto high_before = row_state(high);

		expect(deluge::edits::change_scale(*f.song, deluge::edits::scale::ChangeDegree{.y_visual_within_octave = 3,
		                                                                               .by = 1}))
		    .to_equal(Error::NONE);
		expect(f.clip->noteRows.size()).to_equal(1); // one row merged into the other
		const Action* step = actionLogger.firstAction[BEFORE];
		expect(row_pairs_in(step)).to_equal(2UZ);
		const auto low_after = row_state(low);
		const auto high_after = row_state(high);

		for (int round = 0; round < 2; round++) {
			expect(undo()).to_be_true();
			expect(row_state(low)).to_equal(low_before);
			expect(row_state(high)).to_equal(high_before);
			for (std::size_t i = 0; i < 2; i++) {
				NoteRow* row = f.clip->find_row(i == 0 ? low : high);
				expect(row).not_().to_be_null();
				if (row != nullptr) {
					expect(lane_positions(*row)).to_equal(lanes[i]);
				}
			}
			expect(redo()).to_be_true();
			expect(f.clip->noteRows.size()).to_equal(1);
			expect(row_state(low)).to_equal(low_after);
			expect(row_state(high)).to_equal(high_after);
		}
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("undoes velocities across rows by their pairs", _ {
		spec::SongFixture f = two_rows();
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
		actionLogger.deleteAllLogs();
		const auto velocities = [&](int32_t pitch) {
			std::vector<int32_t> out;
			for (const Note& note : f.clip->getNoteRowForYNote(pitch)->notes()) {
				out.push_back(note.velocity);
			}
			return out;
		};
		const std::vector<int32_t> low = velocities(kPitch);
		const std::vector<int32_t> high = velocities(kPitch + 2);
		const std::array<project::NoteSpan, 2> spans{
		    project::NoteSpan{.row = address_at(*f.clip), .pos = 0, .length = 36},
		    project::NoteSpan{.row = address_at(*f.clip, kPitch + 2), .pos = 0, .length = 36}};
		deluge::edits::SetNoteParams edit{spans, {.param = project::NoteParam::VELOCITY, .offset = 10}};
		expect(apply_step(*f.song, edit, ActionType::NOTE_EDIT)).to_equal(Error::NONE);
		const Action* step = actionLogger.firstAction[BEFORE];
		expect(row_pairs_in(step)).to_equal(2UZ);
		expect(velocities(kPitch)).not_().to_equal(low);
		expect(undo()).to_be_true();
		expect(velocities(kPitch)).to_equal(low);
		expect(velocities(kPitch + 2)).to_equal(high);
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
		expect(deluge::ports::clip_edits().delete_kit_row(address)).to_be_true();
		expect(row_with_id(address.row)).to_be_null();
		expect(undo()).to_be_true();
		expect(row_with_id(address.row)).not_().to_be_null();
		expect(undo()).to_be_true();
		row = row_with_id(address.row);
		expect(row != nullptr ? keys_of(row->notes()) : std::vector<int32_t>{}).to_equal(keys);
	});

	it("keeps a kit clip's row order through a note edit's undo", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin();
		InstrumentClip* clip = getCurrentInstrumentClip();
		// A loaded kit's rows hold rising y, which a move leaves as it is
		for (int32_t i = 0; i < std::ssize(clip->noteRows); i++) {
			clip->noteRows[i].setY(static_cast<int16_t>(i));
		}
		const std::optional<project::NoteRowAddress> first = deluge::bridge::address_of(*clip, clip->noteRows[0]);
		expect(first.has_value()).to_be_true();
		if (!first) {
			return;
		}
		expect(deluge::ports::clip_edits().move_kit_row(*first, 1)).to_be_true();
		const std::vector<uint32_t> moved = row_order();
		const NoteRow* with_notes = nullptr;
		for (const NoteRow& row : clip->noteRows) {
			if (!row.notes().empty()) {
				with_notes = &row;
				break;
			}
		}
		expect(with_notes).not_().to_be_null();
		if (with_notes == nullptr) {
			return;
		}
		const std::optional<project::NoteRowAddress> address = deluge::bridge::address_of(*clip, *with_notes);
		const int32_t key = with_notes->notes()[0].pos;
		deluge::edits::NudgeNote nudge{address.value_or(project::NoteRowAddress{}), key, 1, false, false};
		expect(apply_step(*currentSong, nudge, ActionType::NOTE_NUDGE)).to_equal(Error::NONE);
		expect(undo()).to_be_true();
		expect(row_order()).to_equal(moved);
	});

	it("finishes a take on a row a step holds with no render allocation or write, the drain trimming it", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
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
		const uint32_t writes = deluge::render_record_writes();
		deluge::memory::noteRenderBlock(true);
		f.clip->finishLinearRecording(stack, nullptr, 0);
		deluge::memory::noteRenderBlock(false);
		expect(deluge::render_model_allocations()).to_equal(allocations);
		expect(deluge::render_record_writes()).to_equal(writes);
		deluge::channel::record_recording_changes(*f.song); // the drain trims the take
		expect(keys_at(*f.clip)).to_equal(kept);
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("finishes a take on a row a step before the take holds with no render allocation or write", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
		f.clip->setLoopLength(3072);
		std::vector<int32_t> kept;
		for (int32_t n = 0; n < 200; n++) {
			spec::add_note(f.clip, kPitch, n * 12, 1);
			kept.push_back(n * 12);
		}
		f.clip->setLoopLength(kept.back());
		kept.pop_back(); // the last note sits at the loop's end: the take's finish moves it out
		actionLogger.deleteAllLogs();
		deluge::edits::NudgeNote nudge{address_at(*f.clip), 1200, 1, false, false};
		expect(apply_step(*f.song, nudge, ActionType::NOTE_NUDGE)).to_equal(Error::NONE);
		kept[100] = 1201;
		alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, f.song, f.clip);
		expect(f.clip->beginLinearRecording(stack, 0)).to_equal(Error::NONE);
		const uint32_t allocations = deluge::render_model_allocations();
		const uint32_t writes = deluge::render_record_writes();
		deluge::memory::noteRenderBlock(true);
		f.clip->finishLinearRecording(stack, nullptr, 0);
		deluge::memory::noteRenderBlock(false);
		expect(deluge::render_model_allocations()).to_equal(allocations);
		expect(deluge::render_record_writes()).to_equal(writes);
		deluge::channel::record_recording_changes(*f.song); // the drain trims the take
		expect(keys_at(*f.clip)).to_equal(kept);
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("finishes a take on a row an undo in the take put back with no render allocation or write", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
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
		expect(undo()).to_be_true();
		const uint32_t allocations = deluge::render_model_allocations();
		const uint32_t writes = deluge::render_record_writes();
		deluge::memory::noteRenderBlock(true);
		f.clip->finishLinearRecording(stack, nullptr, 0);
		deluge::memory::noteRenderBlock(false);
		expect(deluge::render_model_allocations()).to_equal(allocations);
		expect(deluge::render_record_writes()).to_equal(writes);
		deluge::channel::record_recording_changes(*f.song); // the drain trims the take
		expect(keys_at(*f.clip)).to_equal(kept);
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("undoes a multiply's notes by the step's row pairs", _ {
		spec::SongFixture f = two_rows();
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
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

	it("notes no row when the clip's rows are drawn", _ {
		spec::SongFixture f = two_rows();
		deluge::ui::scenes::bind::SquareEdges edges{};
		for (std::size_t x = 0; x < edges.size(); ++x) {
			edges[x] = static_cast<int32_t>(x) * 6;
		}
		const auto& facts = deluge::ports::clip_row_facts();
		project::Transaction transaction{f.song->project};
		const auto [cells, clip_cells] = [&] {
			const deluge::edits::RecordInto recording{transaction};
			const project::LaneWriteScope edit{project::LaneWrite::Edit};
			return std::pair{facts.row_cells(address_at(*f.clip), edges),
			                 facts.clip_row_cells(project::ClipAddress{f.clip->id()}, 0, edges)};
		}();
		expect(cells.size()).to_equal(3UZ);
		expect(clip_cells.has_value() ? clip_cells->cells.size() : 0UZ).to_equal(3UZ);
		expect(transaction.take().of<project::NoteRowRecords>().size()).to_equal(0UZ);
		spec::make_current(nullptr);
	});

	it("counts a note row or clip field written on the render", _ {
		spec::SongFixture f = two_rows();
		NoteRow* row = f.clip->getNoteRowForYNote(kPitch);
		const uint32_t before = deluge::render_record_writes();
		const uint32_t faults = deluge::render_note_row_faults();
		const int32_t offset = f.clip->colourOffset() + 1; // read off the render: the render reads no clip's record
		{
			const deluge::RenderWriteProbe probe;
			deluge::memory::noteRenderBlock(true);
			static_cast<void>(row->write_notes());
			f.clip->setColourOffset(offset);
			deluge::memory::noteRenderBlock(false);
		}
		expect(std::pair{deluge::render_record_writes(), deluge::render_note_row_faults()})
		    .to_equal(std::pair{before + 2, faults});
		{
			const project::LaneWriteScope seed{project::LaneWrite::Fresh}; // no step holds these
			static_cast<void>(row->write_notes());
			f.clip->setColourOffset(f.clip->colourOffset() + 1);
		}
		expect(deluge::render_record_writes()).to_equal(before + 2);
		spec::make_current(nullptr);
	});
});
// clang-format on

DELUGE_SPEC(note_row_undo_spec, note_row_undo)
