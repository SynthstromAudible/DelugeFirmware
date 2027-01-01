// A kit clip's rows as records: which rows it has and their order, read and put back through the song's row access.

#include "app/hosts.h"
#include "definitions_cxx.hpp"
#include "libdeluge/system.h"
#include "memory/heaps.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/consequence/consequence.h"
#include "model/consequence/consequence_edit.h"
#include "model/drum/gate_drum.h"
#include "model/drum/midi_drum.h"
#include "model/edits/edit.h"
#include "model/edits/kit_row_edits.h"
#include "model/edits/record_pairs.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/row_mute.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/note/row_params.h"
#include "model/project_bridge/param_held.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/song.h"
#include "model/topology/track_table.h"
#include "modulation/action/action_type.h"
#include "modulation/params/param_collection_summary.h"
#include "playback/playback_handler.h"
#include "processing/players/player_block.h"
#include "processing/sound/sound.h"
#include "processing/sound/sound_drum.h"
#include "project/capture_stores.h"
#include "project/doc_drum.h"
#include "project/lane_write_scope.h"
#include "project/note.h"
#include "project/note_address.h"
#include "project/shared.h"
#include "project/topology/ids.h"
#include "util/render_model_writes.h"

#include "support/note_expression.h"
#include "support/row_playing.h"
#include "support/song_fixture.h"
#include "ui/scenes/root_kinds.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.project.row_order;

using namespace deluge::ui::scenes;
using namespace spec::row_playing;
using deluge::project::NoteRowId;

namespace {

/// @return The ids of @p clip's rows, in order.
std::vector<NoteRowId> row_ids(const InstrumentClip& clip) {
	std::vector<NoteRowId> ids;
	for (const NoteRow& row : clip.noteRows) {
		ids.push_back(row.row_id().value_or(NoteRowId{0}));
	}
	return ids;
}

/// @return @p f's clip's row order as the song's records read it; empty for none.
std::vector<NoteRowId> recorded_order(spec::SongFixture& f) {
	const deluge::project::Shared<deluge::project::RowOrder> order =
	    f.song->project.row_order_version(deluge::project::ClipId{f.clip->id()});
	return order ? order->rows : std::vector<NoteRowId>{};
}

/// @brief A note at @p pos on @p row, a spec's seed no step holds.
void seed_note(NoteRow& row, int32_t pos) {
	const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Load};
	if (const auto at = row.write_notes().insert_sorted(pos)) {
		row.write_notes()[static_cast<std::size_t>(*at)] = deluge::project::new_note(pos, 6, static_cast<uint8_t>(90));
	}
}

/// @return The note-ons and note-offs the MIDI out sent for @p pitch since the last call, as a pair.
std::pair<int32_t, int32_t> sent(int32_t pitch) {
	const NotesSent notes = notes_sent(pitch);
	return {notes.ons, notes.offs};
}

/// @brief The service pass's end after an edit, its rows published, then the render on for @p ticks.
void played_on(spec::SongFixture& f, int64_t ticks) {
	static_cast<void>(end_pass(f));
	play_until(playbackHandler.getActualSwungTickCount() + ticks);
}

/// @return A kit song whose clip has three gate drum rows.
spec::SongFixture kit_of_three() {
	spec::SongFixture f = spec::make_kit_song();
	for (int32_t i = 0; i < 3; i++) {
		(void)spec::add_drum<GateDrum>(f);
	}
	return f;
}

/// @brief The history a spec's steps go into, from the session view, emptied on the way in and out.
struct History {
	History() {
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession); // a step opens only with a view as the UI
		actionLogger.deleteAllLogs();
	}
	History(const History&) = delete;
	History& operator=(const History&) = delete;
	~History() {
		actionLogger.deleteAllLogs();
		deluge::app::take_down_uis();
		spec::make_current(nullptr);
	}
};

bool undo() {
	return actionLogger.revert(BEFORE, false, false);
}

bool redo() {
	return actionLogger.revert(AFTER, false, false);
}

/// @brief A write that takes one row out of a kit clip, as a removal's does.
class TakeRow final : public deluge::edits::Edit {
public:
	TakeRow(InstrumentClip& clip, int32_t index) : clip_(clip), index_(index) {}
	Error apply(deluge::edits::Context& ctx) override {
		deluge::edits::writes::take_kit_clip_row(ctx.song, clip_, index_);
		return Error::NONE;
	}

private:
	InstrumentClip& clip_;
	int32_t index_;
};

/// @brief A write that makes one row in a kit clip under a new id, as an addition's does.
class MakeRow final : public deluge::edits::Edit {
public:
	MakeRow(InstrumentClip& clip, int32_t at) : clip_(clip), at_(at) {}
	Error apply(deluge::edits::Context& ctx) override {
		const NoteRow* row = deluge::edits::writes::make_kit_clip_row(ctx.song, clip_, at_,
		                                                              ctx.model.topology.mint_note_row(), std::nullopt);
		return row != nullptr ? Error::NONE : Error::INSUFFICIENT_RAM;
	}

private:
	InstrumentClip& clip_;
	int32_t at_;
};

/// @brief A write that makes a kit row with its clip's order unnoted, as an instrument change makes its rows.
class MakeUnordered final : public deluge::edits::Edit {
public:
	explicit MakeUnordered(InstrumentClip& clip) : clip_(clip) {}
	Error apply(deluge::edits::Context& ctx) override {
		const NoteRow* row = nullptr;
		deluge::bridge::with_clip_stack(
		    ctx.song, clip_, [&](auto* clip_stack) { row = clip_.createNewNoteRowForKit(clip_stack, false); });
		return row != nullptr ? Error::NONE : Error::INSUFFICIENT_RAM;
	}

private:
	InstrumentClip& clip_;
};

/// @return How many note-row pairs the newest step's records hold.
std::size_t newest_row_pairs() {
	const Action* step = actionLogger.firstAction[BEFORE];
	std::size_t pairs = 0;
	for (const Consequence* c = step != nullptr ? step->firstConsequence : nullptr; c != nullptr; c = c->next) {
		if (c->type != Consequence::CONSEQUENCE_EDIT) {
			continue;
		}
		const auto* record =
		    dynamic_cast<const deluge::edits::RecordPairs*>(static_cast<const ConsequenceEdit*>(c)->inverse());
		if (record != nullptr) {
			pairs += record->pairs().of<deluge::project::NoteRowRecords>().size();
		}
	}
	return pairs;
}

/// @return How many inverses the newest step holds besides its record pairs.
std::size_t newest_step_inverse_count() {
	const Action* step = actionLogger.firstAction[BEFORE];
	std::size_t inverses = 0;
	for (const Consequence* c = step != nullptr ? step->firstConsequence : nullptr; c != nullptr; c = c->next) {
		const auto* edit =
		    c->type == Consequence::CONSEQUENCE_EDIT ? static_cast<const ConsequenceEdit*>(c)->inverse() : nullptr;
		if (edit == nullptr || dynamic_cast<const deluge::edits::RecordPairs*>(edit) == nullptr) {
			inverses++;
		}
	}
	return inverses;
}

/// @brief Applies @p edit, a kit-row edit, in a step of its own as a gesture does; @p step is set to it.
Error in_a_step(spec::SongFixture& f, deluge::edits::ReversibleEdit& edit, Action** step = nullptr) {
	deluge::edits::Context ctx{*f.song, f.song->project};
	return deluge::edits::apply(
	    ctx, edit,
	    deluge::edits::StepOpening{.type = ActionType::KIT_ROW_EDIT, .addition = ActionAddition::NOT_ALLOWED}, step);
}

/// @brief Applies @p edit, a kit-row edit, in @p step.
Error in_step(spec::SongFixture& f, deluge::edits::ReversibleEdit& edit, Action* step) {
	deluge::edits::Context ctx{*f.song, f.song->project};
	return deluge::edits::apply(ctx, edit, step);
}

/// @return @p f's clip's row at @p index, by its address.
deluge::project::NoteRowAddress address_of_row(spec::SongFixture& f, int32_t index) {
	return {.clip = deluge::project::ClipId{f.clip->id()}, .row = *f.clip->noteRows[index].row_id()};
}

/// @return The ids of the kit rows @p clip's rows play, in order.
std::vector<std::optional<deluge::project::KitRowId>> links(const InstrumentClip& clip) {
	std::vector<std::optional<deluge::project::KitRowId>> ids;
	for (const NoteRow& row : clip.noteRows) {
		ids.push_back(row.doc_kit_row());
	}
	return ids;
}

/// @brief Applies @p edit in a kit-row step of its own, as a gesture does.
Error in_a_step(spec::SongFixture& f, deluge::edits::Edit& edit) {
	deluge::edits::Context ctx{*f.song, f.song->project};
	return deluge::edits::apply(
	    ctx, edit,
	    deluge::edits::StepOpening{.type = ActionType::KIT_ROW_EDIT, .addition = ActionAddition::NOT_ALLOWED});
}

/// @brief @p f's clip made its instrument's active clip, as a launch makes it.
void launched(spec::SongFixture& f) {
	alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
	static_cast<void>(
	    f.instrument->setActiveClip(setupModelStackWithTimelineCounter(memory, f.song, f.clip), PgmChangeSend::NEVER));
}

/// @return A kit song of two sound drums, its clip active and settled, whose clip has a row for the first drum only:
///         the second is in the kit with no row in the clip, for a relink to give the row.
spec::SongFixture sound_kit_with_spare(SoundDrum*& played, SoundDrum*& spare) {
	spec::SongFixture f = spec::make_kit_song();
	played = spec::add_drum<SoundDrum>(f);
	spare = spec::add_drum<SoundDrum>(f);
	{
		const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
		alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
		int32_t index = 0;
		static_cast<void>(f.clip->getNoteRowForDrum(spare, &index));
		f.clip->deleteNoteRow(setupModelStackWithTimelineCounter(memory, f.song, f.clip), index);
	}
	launched(f);
	settled(f);
	return f;
}

/// @return The params @p drum plays on the render, read as a render block reads them.
const ParamManagerForTimeline* played_on_render(spec::SongFixture& f, Drum& drum) {
	deluge::memory::noteRenderBlock(true);
	const ParamManagerForTimeline* played = static_cast<Kit*>(f.clip->output)->played_params(drum);
	deluge::memory::noteRenderBlock(false);
	return played;
}

/// @return The row of @p clip whose id is @p id, or nullptr.
NoteRow* row_with_id(InstrumentClip& clip, NoteRowId id) {
	for (NoteRow& row : clip.noteRows) {
		if (row.row_id() == id) {
			return &row;
		}
	}
	return nullptr;
}

/// @brief A kit song of three rows whose middle row, A, has pressure lanes and is removed in a step, then a row B is
///        added for A's drum and removed, each in a step of its own. @p a and @p b are set to the two rows' ids.
spec::SongFixture slot_taken_twice(NoteRowId& a, NoteRowId& b) {
	namespace ne = deluge::ui::test::note_expression;
	spec::SongFixture f = kit_of_three();
	const deluge::project::NoteRowAddress row = address_of_row(f, 1);
	const std::optional<deluge::project::KitRowId> drum = f.clip->noteRows[1].doc_kit_row();
	ne::set_expression(row, ne::kPressure, 0, 24, ne::stored(100));
	a = row.row;
	deluge::edits::RemoveNoteRow remove_a{row.clip, a};
	static_cast<void>(in_a_step(f, remove_a));
	deluge::edits::AddNoteRow add_b{row.clip, 1, drum, std::nullopt, std::nullopt};
	static_cast<void>(in_a_step(f, add_b));
	b = add_b.id().value_or(NoteRowId{0});
	deluge::edits::RemoveNoteRow remove_b{row.clip, b};
	static_cast<void>(in_a_step(f, remove_b));
	return f;
}

} // namespace

// clang-format off
describe kit_row_records("a kit clip's rows as records", ${
	it("reads a kit clip's order from its rows", _ {
		spec::SongFixture f = kit_of_three();
		expect(std::ssize(f.clip->noteRows)).to_equal(std::ptrdiff_t{3});
		expect(recorded_order(f)).to_equal(row_ids(*f.clip));
	});

	it("has no order for a melodic clip", _ {
		spec::SongFixture f = spec::make_synth_song();
		expect(static_cast<bool>(f.song->project.row_order_version(deluge::project::ClipId{f.clip->id()})))
		    .to_be_false();
	});

	it("puts a kit clip's rows in a recorded order", _ {
		spec::SongFixture f = kit_of_three();
		const std::vector<NoteRowId> ids = row_ids(*f.clip);
		{
			const deluge::project::LaneWriteScope undo{deluge::project::LaneWrite::Undo};
			deluge::project::RowOrderRecords::restore(
			    f.song->project, f.clip->id(),
			    deluge::project::Shared<deluge::project::RowOrder>::make(deluge::project::RowOrder{{ids[2], ids[0]}}),
			    {});
		}
		expect(row_ids(*f.clip)).to_equal(std::vector<NoteRowId>{ids[2], ids[0], ids[1]});
	});

	it("makes a kit row an undo brings back by its record", _ {
		spec::SongFixture f = kit_of_three();
		const History history;
		const std::vector<NoteRowId> ids = row_ids(*f.clip);
		const Drum* drum1 = f.clip->noteRows[1].drum;
		TakeRow take{*f.clip, 1};
		expect(in_a_step(f, take)).to_equal(Error::NONE);
		expect(row_ids(*f.clip)).to_equal(std::vector<NoteRowId>{ids[0], ids[2]});
		expect(undo()).to_be_true();
		expect(row_ids(*f.clip)).to_equal(ids);
		expect(f.clip->noteRows[1].drum).to_equal(drum1);
		expect(redo()).to_be_true();
		expect(row_ids(*f.clip)).to_equal(std::vector<NoteRowId>{ids[0], ids[2]});
	});

	it("drops a kit row an undo takes away", _ {
		spec::SongFixture f = kit_of_three();
		const History history;
		const std::vector<NoteRowId> ids = row_ids(*f.clip);
		MakeRow make{*f.clip, 1};
		expect(in_a_step(f, make)).to_equal(Error::NONE);
		expect(std::ssize(f.clip->noteRows)).to_equal(std::ptrdiff_t{4});
		expect(undo()).to_be_true();
		expect(row_ids(*f.clip)).to_equal(ids);
	});

	it("undoes a row added at the bottom, its colour too", _ {
		spec::SongFixture f = kit_of_three();
		const History history;
		const std::vector<NoteRowId> ids = row_ids(*f.clip);
		const int16_t offset = f.clip->colourOffset();
		deluge::edits::AddNoteRow add{deluge::project::ClipId{f.clip->id()}, 0, std::nullopt, std::nullopt,
		                              static_cast<int16_t>(offset - 1)};
		expect(in_a_step(f, add)).to_equal(Error::NONE);
		expect(newest_step_inverse_count()).to_equal(0UZ);
		expect(std::ssize(f.clip->noteRows)).to_equal(std::ptrdiff_t{4});
		expect(f.clip->colourOffset()).to_equal(static_cast<int16_t>(offset - 1));
		expect(undo()).to_be_true();
		expect(row_ids(*f.clip)).to_equal(ids);
		expect(f.clip->colourOffset()).to_equal(offset);
		expect(redo()).to_be_true();
		expect(std::ssize(f.clip->noteRows)).to_equal(std::ptrdiff_t{4});
		expect(f.clip->noteRows[0].row_id()).to_equal(add.id());
		expect(f.clip->colourOffset()).to_equal(static_cast<int16_t>(offset - 1));
	});

	it("undoes a removed row with its notes, place and link", _ {
		spec::SongFixture f = kit_of_three();
		const History history;
		seed_note(f.clip->noteRows[0], 0);
		seed_note(f.clip->noteRows[2], 12);
		seed_note(f.clip->noteRows[2], 24);
		const std::vector<NoteRowId> ids = row_ids(*f.clip);
		const Drum* drum2 = f.clip->noteRows[2].drum;
		deluge::edits::RemoveNoteRow remove{deluge::project::ClipId{f.clip->id()}, ids[2]};
		expect(in_a_step(f, remove)).to_equal(Error::NONE);
		expect(newest_step_inverse_count()).to_equal(0UZ);
		expect(row_ids(*f.clip)).to_equal(std::vector<NoteRowId>{ids[0], ids[1]});
		expect(undo()).to_be_true();
		expect(row_ids(*f.clip)).to_equal(ids);
		if (std::ssize(f.clip->noteRows) != 3) {
			return;
		}
		expect(std::ssize(f.clip->noteRows[2].notes())).to_equal(std::ptrdiff_t{2});
		expect(f.clip->noteRows[2].drum).to_equal(drum2);
		expect(redo()).to_be_true();
		expect(row_ids(*f.clip)).to_equal(std::vector<NoteRowId>{ids[0], ids[1]});
	});

	it("undoes a sweep of empty rows in one step, in order", _ {
		spec::SongFixture f = kit_of_three();
		(void)spec::add_drum<GateDrum>(f);
		const History history;
		seed_note(f.clip->noteRows[0], 0);
		seed_note(f.clip->noteRows[2], 0);
		const std::vector<NoteRowId> ids = row_ids(*f.clip);
		const std::vector<std::optional<deluge::project::KitRowId>> linked = links(*f.clip);
		Action* step = nullptr;
		deluge::edits::RemoveNoteRow first{deluge::project::ClipId{f.clip->id()}, ids[1]};
		expect(in_a_step(f, first, &step)).to_equal(Error::NONE);
		deluge::edits::RemoveNoteRow second{deluge::project::ClipId{f.clip->id()}, ids[3]};
		expect(in_step(f, second, step)).to_equal(Error::NONE);
		expect(row_ids(*f.clip)).to_equal(std::vector<NoteRowId>{ids[0], ids[2]});
		expect(undo()).to_be_true();
		expect(row_ids(*f.clip)).to_equal(ids);
		expect(links(*f.clip)).to_equal(linked);
		expect(redo()).to_be_true();
		expect(row_ids(*f.clip)).to_equal(std::vector<NoteRowId>{ids[0], ids[2]});
	});

	it("undoes a row move", _ {
		spec::SongFixture f = kit_of_three();
		const History history;
		const std::vector<NoteRowId> ids = row_ids(*f.clip);
		deluge::edits::MoveNoteRow move{deluge::project::ClipId{f.clip->id()}, ids[0], 2};
		expect(in_a_step(f, move)).to_equal(Error::NONE);
		expect(newest_step_inverse_count()).to_equal(0UZ);
		expect(row_ids(*f.clip)).to_equal(std::vector<NoteRowId>{ids[1], ids[2], ids[0]});
		expect(undo()).to_be_true();
		expect(row_ids(*f.clip)).to_equal(ids);
		expect(redo()).to_be_true();
		expect(row_ids(*f.clip)).to_equal(std::vector<NoteRowId>{ids[1], ids[2], ids[0]});
	});

	it("undoes a row move past a row made since by no step, which keeps its place", _ {
		spec::SongFixture f = kit_of_three();
		const History history;
		const std::vector<NoteRowId> ids = row_ids(*f.clip);
		deluge::edits::MoveNoteRow move{deluge::project::ClipId{f.clip->id()}, ids[0], 2};
		expect(in_a_step(f, move)).to_equal(Error::NONE);
		const NoteRow* made = nullptr;
		deluge::bridge::with_clip_stack(*f.song, *f.clip,
		                                [&](auto* clip_stack) { made = f.clip->createNewNoteRowForKit(clip_stack, true); });
		expect(made).not_().to_be_null();
		const std::vector<NoteRowId> moved = row_ids(*f.clip);
		if (made == nullptr || moved.size() != 4) {
			return;
		}
		expect(undo()).to_be_true();
		expect(row_ids(*f.clip)).to_equal(std::vector<NoteRowId>{ids[0], moved[0], ids[1], ids[2]});
	});

	it("undoes a row's removal past a row made since by no step", _ {
		spec::SongFixture f = kit_of_three();
		const History history;
		const std::vector<NoteRowId> ids = row_ids(*f.clip);
		deluge::edits::RemoveNoteRow remove{deluge::project::ClipId{f.clip->id()}, ids[1]};
		expect(in_a_step(f, remove)).to_equal(Error::NONE);
		const NoteRow* made = nullptr;
		deluge::bridge::with_clip_stack(*f.song, *f.clip, [&](auto* clip_stack) {
			made = f.clip->createNewNoteRowForKit(clip_stack, false);
		});
		expect(made).not_().to_be_null();
		const std::vector<NoteRowId> left = row_ids(*f.clip);
		if (made == nullptr || left.size() != 3) {
			return;
		}
		expect(undo()).to_be_true();
		expect(row_ids(*f.clip)).to_equal(std::vector<NoteRowId>{ids[0], ids[1], ids[2], left[2]});
	});

	it("brings a removed row back playing none when its drum has gone", _ {
		spec::SongFixture f = kit_of_three();
		const History history;
		auto* kit = static_cast<Kit*>(f.instrument);
		const std::vector<NoteRowId> ids = row_ids(*f.clip);
		const std::optional<deluge::project::KitRowId> kit_row = f.clip->noteRows[1].doc_kit_row();
		deluge::edits::RemoveNoteRow remove{deluge::project::ClipId{f.clip->id()}, ids[1]};
		expect(in_a_step(f, remove)).to_equal(Error::NONE);
		deluge::edits::RemoveKitRow gone{deluge::project::TrackId{kit->id().value_or(0)},
		                                 kit_row.value_or(deluge::project::KitRowId{0})};
		expect(in_step(f, gone, nullptr)).to_equal(Error::NONE);
		expect(undo()).to_be_true();
		expect(row_ids(*f.clip)).to_equal(ids);
		if (std::ssize(f.clip->noteRows) != 3) {
			return;
		}
		expect(f.clip->noteRows[1].drum).to_be_null();
	});

	it("brings a removed row's expression lanes back", _ {
		namespace ne = deluge::ui::test::note_expression;
		spec::SongFixture f = kit_of_three();
		const History history;
		const deluge::project::NoteRowAddress row = address_of_row(f, 1);
		ne::set_expression(row, ne::kPressure, 0, 24, ne::stored(100));
		ne::set_expression(row, ne::kPressure, 24, 24, ne::stored(40));
		expect(ne::expression_at(row, ne::kPressure, 12)).to_equal(ne::stored(100));
		deluge::edits::RemoveNoteRow remove{row.clip, row.row};
		expect(in_a_step(f, remove)).to_equal(Error::NONE);
		expect(undo()).to_be_true();
		expect(ne::expression_at(row, ne::kPressure, 12)).to_equal(ne::stored(100));
		expect(ne::expression_at(row, ne::kPressure, 36)).to_equal(ne::stored(40));
		expect(redo()).to_be_true();
		expect(undo()).to_be_true();
		expect(ne::expression_at(row, ne::kPressure, 12)).to_equal(ne::stored(100));
	});

	it("marks a removed row's expression lanes automated when an undo brings them back", _ {
		namespace ne = deluge::ui::test::note_expression;
		spec::SongFixture f = kit_of_three();
		const History history;
		const deluge::project::NoteRowAddress row = address_of_row(f, 1);
		ne::set_expression(row, ne::kPressure, 0, 24, ne::stored(100));
		ne::set_expression(row, ne::kPressure, 24, 24, ne::stored(40));
		deluge::edits::RemoveNoteRow remove{row.clip, row.row};
		expect(in_a_step(f, remove)).to_equal(Error::NONE);
		expect(undo()).to_be_true();
		expect(std::ssize(f.clip->noteRows)).to_equal(std::ptrdiff_t{3});
		if (std::ssize(f.clip->noteRows) != 3) {
			return;
		}
		ParamCollectionSummary* summary = f.clip->noteRows[1].params().getExpressionParamSetSummary();
		expect(summary->paramCollection).not_().to_be_null();
		expect(summary->containsAutomation()).to_be_true();
	});

	it("makes no expression set for a row that had none", _ {
		spec::SongFixture f = kit_of_three();
		const History history;
		const deluge::project::NoteRowAddress row = address_of_row(f, 1);
		deluge::edits::RemoveNoteRow remove{row.clip, row.row};
		expect(in_a_step(f, remove)).to_equal(Error::NONE);
		expect(undo()).to_be_true();
		expect(std::ssize(f.clip->noteRows)).to_equal(std::ptrdiff_t{3});
		if (std::ssize(f.clip->noteRows) != 3) {
			return;
		}
		expect(f.clip->noteRows[1].params().getExpressionParamSet()).to_be_null();
	});

	it("undoes a row's drum flip", _ {
		spec::SongFixture f = kit_of_three();
		const History history;
		auto* kit = static_cast<Kit*>(f.instrument);
		deluge::edits::AddKitRow spare{deluge::project::TrackId{kit->id().value_or(0)}, INT32_MAX,
		                               deluge::project::DocDrum::with_identity({.drum_type = DrumType::GATE, .channel = 3})};
		expect(in_step(f, spare, nullptr)).to_equal(Error::NONE);
		Drum* const before = f.clip->noteRows[0].drum;
		Drum* const flipped = spare.id() ? kit->drumWithId(std::to_underlying(*spare.id())) : nullptr;
		expect(flipped).not_().to_be_null();
		deluge::edits::SetNoteRowKitRow flip{deluge::project::ClipId{f.clip->id()}, *f.clip->noteRows[0].row_id(),
		                                     spare.id()};
		expect(in_a_step(f, flip)).to_equal(Error::NONE);
		expect(f.clip->noteRows[0].drum).to_equal(flipped);
		expect(newest_step_inverse_count()).to_equal(0UZ);
		expect(undo()).to_be_true();
		expect(f.clip->noteRows[0].drum).to_equal(before);
		expect(redo()).to_be_true();
		expect(f.clip->noteRows[0].drum).to_equal(flipped);
	});

	it("undoes a preset browse's drum swaps in one step", _ {
		spec::SongFixture f = kit_of_three();
		const History history;
		auto* kit = static_cast<Kit*>(f.instrument);
		const deluge::project::TrackId track{kit->id().value_or(0)};
		const std::optional<uint32_t> first = f.clip->noteRows[1].drum->id();
		const auto linked = links(*f.clip);
		Action* step = nullptr;
		deluge::edits::AdoptKitRowDrum one{track, *spec::detail::place<GateDrum>(), "G1", f.clip->noteRows[1].doc_kit_row()};
		expect(in_a_step(f, one, &step)).to_equal(Error::NONE);
		expect(one.id().has_value()).to_be_true();
		deluge::edits::AdoptKitRowDrum two{track, *spec::detail::place<GateDrum>(), "G2", one.id()};
		expect(in_step(f, two, step)).to_equal(Error::NONE);
		expect(two.id().has_value()).to_be_true();
		expect(f.clip->noteRows[1].drum).to_equal(two.id() ? kit->drumWithId(std::to_underlying(*two.id())) : nullptr);
		expect(newest_step_inverse_count()).to_equal(0UZ);
		expect(undo()).to_be_true();
		const Drum* const back = f.clip->noteRows[1].drum;
		expect(back != nullptr ? back->id() : std::nullopt).to_equal(first); // the kit's restore gives its drum back
		expect(links(*f.clip)).to_equal(linked);
	});

	it("keeps a row made with its clip's order unnoted out of its step", _ {
		spec::SongFixture f = kit_of_three();
		const History history;
		MakeUnordered make{*f.clip};
		expect(in_a_step(f, make)).to_equal(Error::NONE);
		expect(std::ssize(f.clip->noteRows)).to_equal(std::ptrdiff_t{4});
		expect(newest_row_pairs()).to_equal(0UZ);
	});

	it("plays no note of a row muted while it plays", _ {
		spec::SongFixture f = spec::make_midi_song();
		add_note(*row_of(f, *f.clip, 60), 0, 12);
		add_note(*row_of(f, *f.clip, 60), 48, 12);
		settled(f);
		const History history;
		const Playing playing{f};
		play_until(20);
		expect(sent(60)).to_equal(std::pair{1, 1});
		deluge::edits::toggle_row_mute(*f.clip, *f.clip->getNoteRowForYNote(60), *f.song);
		played_on(f, 40);
		expect(f.clip->getNoteRowForYNote(60)->muted()).to_be_true();
		expect(sent(60)).to_equal(std::pair{0, 0});
	});

	it("mutes a row again when an undo takes its unmute back", _ {
		spec::SongFixture f = spec::make_midi_song();
		NoteRow* row = row_of(f, *f.clip, 60);
		add_note(*row, 38, 96); // begun two ticks before the unmute: within the lateness a MIDI note may start
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
			row->setMuted(true);
		}
		settled(f);
		const History history;
		const Playing playing{f};
		play_until(40);
		deluge::edits::toggle_row_mute(*f.clip, *f.clip->getNoteRowForYNote(60), *f.song);
		expect(sent(60)).to_equal(std::pair{1, 0});
		played_on(f, 10);
		expect(sent(60)).to_equal(std::pair{0, 0});
		expect(undo()).to_be_true();
		played_on(f, 2);
		expect(f.clip->getNoteRowForYNote(60)->muted()).to_be_true();
	});

	it("resumes a row when an undo unmutes it", _ {
		spec::SongFixture f = spec::make_midi_song();
		add_note(*row_of(f, *f.clip, 60), 38, 96);
		settled(f);
		const History history;
		const Playing playing{f};
		play_until(30);
		deluge::edits::toggle_row_mute(*f.clip, *f.clip->getNoteRowForYNote(60), *f.song);
		played_on(f, 10); // the note's start passes while the row is muted
		expect(sent(60)).to_equal(std::pair{0, 0});
		expect(undo()).to_be_true();
		played_on(f, 1);
		expect(f.clip->getNoteRowForYNote(60)->muted()).to_be_false();
		expect(sent(60)).to_equal(std::pair{1, 0});
	});

	it("resumes a kit row when an undo unmutes it", _ {
		spec::SongFixture f = spec::make_kit_song();
		auto* drum = spec::add_drum<MIDIDrum>(f);
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
			drum->setNote(36);
		}
		add_note(f.clip->noteRows[0], 38, 96);
		settled(f);
		const History history;
		const Playing playing{f};
		play_until(30);
		deluge::edits::toggle_row_mute(*f.clip, f.clip->noteRows[0], *f.song);
		played_on(f, 10); // the note's start passes while the row is muted
		expect(sent(36)).to_equal(std::pair{0, 0});
		expect(undo()).to_be_true();
		played_on(f, 1);
		expect(f.clip->noteRows[0].muted()).to_be_false();
		expect(sent(36)).to_equal(std::pair{1, 0});
	});

	it("stops nothing for a muted row an undo brings back", _ {
		spec::SongFixture f = spec::make_kit_song();
		auto* drum = spec::add_drum<MIDIDrum>(f);
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
			drum->setNote(36);
		}
		(void)spec::add_drum<MIDIDrum>(f);
		add_note(f.clip->noteRows[0], 0, 96);
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
			f.clip->noteRows[0].setMuted(true);
		}
		settled(f);
		const History history;
		const Playing playing{f};
		play_until(40);
		deluge::edits::RemoveNoteRow remove{deluge::project::ClipId{f.clip->id()}, *f.clip->noteRows[0].row_id()};
		expect(in_a_step(f, remove)).to_equal(Error::NONE);
		expect(undo()).to_be_true();
		expect(f.clip->noteRows[0].muted()).to_be_true();
		expect(sent(36)).to_equal(std::pair{0, 0});
	});

	it("keeps one step per mute", _ {
		spec::SongFixture f = spec::make_midi_song();
		add_note(*row_of(f, *f.clip, 60), 0, 12);
		const History history;
		deluge::edits::toggle_row_mute(*f.clip, *f.clip->getNoteRowForYNote(60), *f.song);
		deluge::edits::toggle_row_mute(*f.clip, *f.clip->getNoteRowForYNote(60), *f.song);
		const Action* newest = actionLogger.firstAction[BEFORE];
		expect(newest).not_().to_be_null();
		if (newest == nullptr) {
			return;
		}
		expect(newest->nextAction).not_().to_be_null();
		if (newest->nextAction == nullptr) {
			return;
		}
		expect(newest->nextAction->nextAction).to_be_null();
		expect(undo()).to_be_true();
		expect(f.clip->getNoteRowForYNote(60)->muted()).to_be_true();
		expect(undo()).to_be_true();
		expect(f.clip->getNoteRowForYNote(60)->muted()).to_be_false();
	});

	it("renders a sounding row through its relink from its old params box", _ {
		SoundDrum* played = nullptr;
		SoundDrum* spare = nullptr;
		spec::SongFixture f = sound_kit_with_spare(played, spare);
		const History history;
		NoteRow& row = *f.clip->getNoteRowForDrum(played);
		deluge::model::RowParams* old = &row.params_box();
		const uint32_t retired = deluge::model::retired_row_params();
		deluge::edits::SetNoteRowKitRow relink{deluge::project::ClipId{f.clip->id()}, *row.row_id(),
		                                       deluge::project::KitRowId{*spare->id()}};
		expect(in_a_step(f, relink)).to_equal(Error::NONE);
		expect(static_cast<const Drum*>(row.drum)).to_equal(static_cast<const Drum*>(spare));
		expect(deluge::model::retired_row_params() - retired).to_equal(1u);
		expect(played_on_render(f, *played)).to_equal(static_cast<const ParamManagerForTimeline*>(&old->manager));
		expect(old->manager.containsAnyMainParamCollections()).to_be_true();
		static_cast<void>(end_pass(f));
		start_window(f);
		expect(played_on_render(f, *spare)).to_equal(static_cast<const ParamManagerForTimeline*>(&row.params()));
	});

	it("plays a sounding row on through its relink, reading no row list", _ {
		SoundDrum* played = nullptr;
		SoundDrum* spare = nullptr;
		spec::SongFixture f = sound_kit_with_spare(played, spare);
		seed_note(*f.clip->getNoteRowForDrum(played), 0);
		settled(f);
		const History history;
		const Playing playing{f};
		play_until(3);
		NoteRow& row = *f.clip->getNoteRowForDrum(played);
		const uint32_t faults = deluge::render_row_list_read_faults();
		deluge::edits::SetNoteRowKitRow relink{deluge::project::ClipId{f.clip->id()}, *row.row_id(),
		                                       deluge::project::KitRowId{*spare->id()}};
		expect(in_a_step(f, relink)).to_equal(Error::NONE);
		play_until(playbackHandler.getActualSwungTickCount() + 2);
		played_on(f, 24);
		expect(deluge::render_row_list_read_faults() - faults).to_equal(0u);
		expect(played_on_render(f, *spare)).to_equal(static_cast<const ParamManagerForTimeline*>(&row.params()));
	});

	it("lets the old drum's player go for good on a relink", _ {
		SoundDrum* played = nullptr;
		SoundDrum* spare = nullptr;
		spec::SongFixture f = sound_kit_with_spare(played, spare);
		const History history;
		const Playing playing{f};
		play_until(3);
		NoteRow& row = *f.clip->getNoteRowForDrum(played);
		const ParamCollection* set = row.params().getPatchedParamSet();
		deluge::edits::SetNoteRowKitRow relink{deluge::project::ClipId{f.clip->id()}, *row.row_id(),
		                                       deluge::project::KitRowId{*spare->id()}};
		expect(in_a_step(f, relink)).to_equal(Error::NONE);
		{
			const AudioExcludedSection section;
			deluge::players::playBlock(*f.song); // a render block before the take, its table naming the old box
		}
		play_until(playbackHandler.getActualSwungTickCount() + 2);
		expect(played->player().bound_to(*set)).to_be_false();
	});

	it("patches a relinked row's new drum with the render held", _ {
		SoundDrum* played = nullptr;
		SoundDrum* spare = nullptr;
		spec::SongFixture f = sound_kit_with_spare(played, spare);
		const History history;
		const uint32_t unheld = sound_unheld_initial_patchings();
		deluge::edits::SetNoteRowKitRow relink{deluge::project::ClipId{f.clip->id()},
		                                       *f.clip->getNoteRowForDrum(played)->row_id(),
		                                       deluge::project::KitRowId{*spare->id()}};
		expect(in_a_step(f, relink)).to_equal(Error::NONE);
		expect(sound_unheld_initial_patchings() - unheld).to_equal(0u);
	});

	it("hands the render the new box at the next batch, whoever relinks", _ {
		SoundDrum* played = nullptr;
		SoundDrum* spare = nullptr;
		spec::SongFixture f = sound_kit_with_spare(played, spare);
		const History history;
		NoteRow& row = *f.clip->getNoteRowForDrum(played);
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
			const deluge::model::RecordOperation operation{*f.song, deluge::model::RenderHold::None};
			alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
			row.setDrum(spare, static_cast<Kit*>(f.instrument),
			            deluge::bridge::row_stack_of(memory, *f.song, *f.clip, row));
		}
		static_cast<void>(end_pass(f));
		start_window(f);
		expect(played_on_render(f, *spare)).to_equal(static_cast<const ParamManagerForTimeline*>(&row.params()));
	});

	it("leaves a relinked row's old drum its parked params to play with no row", _ {
		SoundDrum* played = nullptr;
		SoundDrum* spare = nullptr;
		spec::SongFixture f = sound_kit_with_spare(played, spare);
		const History history;
		deluge::edits::SetNoteRowKitRow relink{deluge::project::ClipId{f.clip->id()},
		                                       *f.clip->getNoteRowForDrum(played)->row_id(),
		                                       deluge::project::KitRowId{*spare->id()}};
		expect(in_a_step(f, relink)).to_equal(Error::NONE);
		expect(deluge::bridge::held_params(played, nullptr)).not_().to_be_null();
	});

	it("retires one box for a preset browse and a relink in one step", _ {
		SoundDrum* played = nullptr;
		SoundDrum* spare = nullptr;
		spec::SongFixture f = sound_kit_with_spare(played, spare);
		const History history;
		auto* kit = static_cast<Kit*>(f.instrument);
		const deluge::project::TrackId track{kit->id().value_or(0)};
		NoteRow& row = *f.clip->getNoteRowForDrum(played);
		const uint32_t retired = deluge::model::retired_row_params();
		Action* step = nullptr;
		deluge::edits::AdoptKitRowDrum browse{track, *spec::detail::place<GateDrum>(), "G1", row.doc_kit_row()};
		expect(in_a_step(f, browse, &step)).to_equal(Error::NONE);
		deluge::edits::SetNoteRowKitRow relink{deluge::project::ClipId{f.clip->id()}, *row.row_id(),
		                                       deluge::project::KitRowId{*spare->id()}};
		expect(in_step(f, relink, step)).to_equal(Error::NONE);
		expect(static_cast<const Drum*>(row.drum)).to_equal(static_cast<const Drum*>(spare));
		expect(deluge::model::retired_row_params() - retired).to_equal(1u);
	});

	it("retires one box for two relinks before a take", _ {
		SoundDrum* played = nullptr;
		SoundDrum* spare = nullptr;
		spec::SongFixture f = sound_kit_with_spare(played, spare);
		const History history;
		NoteRow& row = *f.clip->getNoteRowForDrum(played);
		const uint32_t retired = deluge::model::retired_row_params();
		deluge::edits::SetNoteRowKitRow there{deluge::project::ClipId{f.clip->id()}, *row.row_id(),
		                                      deluge::project::KitRowId{*spare->id()}};
		deluge::edits::SetNoteRowKitRow back{deluge::project::ClipId{f.clip->id()}, *row.row_id(),
		                                     deluge::project::KitRowId{*played->id()}};
		expect(in_a_step(f, there)).to_equal(Error::NONE);
		expect(in_a_step(f, back)).to_equal(Error::NONE);
		expect(static_cast<const Drum*>(row.drum)).to_equal(static_cast<const Drum*>(played));
		expect(deluge::model::retired_row_params() - retired).to_equal(1u);
	});

	it("holds nothing for a kit row added", _ {
		spec::SongFixture f = kit_of_three();
		const History history;
		const uint32_t held = deluge::model::held_record_operations();
		deluge::edits::AddNoteRow add{deluge::project::ClipId{f.clip->id()}, 1, std::nullopt,
		                              std::nullopt, std::nullopt};
		expect(in_a_step(f, add)).to_equal(Error::NONE);
		expect(deluge::model::held_record_operations() - held).to_equal(0u);
	});

	it("holds nothing for a kit row removed", _ {
		spec::SongFixture f = kit_of_three();
		const History history;
		const uint32_t held = deluge::model::held_record_operations();
		deluge::edits::RemoveNoteRow remove{deluge::project::ClipId{f.clip->id()}, *f.clip->noteRows[1].row_id()};
		expect(in_a_step(f, remove)).to_equal(Error::NONE);
		expect(deluge::model::held_record_operations() - held).to_equal(0u);
	});

	it("holds nothing for a kit row moved", _ {
		spec::SongFixture f = kit_of_three();
		const History history;
		const uint32_t held = deluge::model::held_record_operations();
		deluge::edits::MoveNoteRow move{deluge::project::ClipId{f.clip->id()}, *f.clip->noteRows[0].row_id(), 2};
		expect(in_a_step(f, move)).to_equal(Error::NONE);
		expect(deluge::model::held_record_operations() - held).to_equal(0u);
	});

	it("holds nothing for a kit row relinked", _ {
		SoundDrum* played = nullptr;
		SoundDrum* spare = nullptr;
		spec::SongFixture f = sound_kit_with_spare(played, spare);
		const History history;
		const uint32_t held = deluge::model::held_record_operations();
		deluge::edits::SetNoteRowKitRow relink{deluge::project::ClipId{f.clip->id()},
		                                       *f.clip->getNoteRowForDrum(played)->row_id(),
		                                       deluge::project::KitRowId{*spare->id()}};
		expect(in_a_step(f, relink)).to_equal(Error::NONE);
		expect(deluge::model::held_record_operations() - held).to_equal(0u);
	});

	it("holds for an unheld operation inside a held one", _ {
		spec::SongFixture f = kit_of_three();
		const uint32_t held = deluge::model::held_record_operations();
		const deluge::model::RecordOperation outer{*f.song};
		const deluge::model::RecordOperation inner{*f.song, deluge::model::RenderHold::None};
		expect(deluge_audio_excluded_depth()).to_equal(1);
		expect(deluge::model::held_record_operations() - held).to_equal(1u);
	});

	it("counts a held operation inside an unheld one", _ {
		spec::SongFixture f = kit_of_three();
		const uint32_t held = deluge::model::held_record_operations();
		{
			const deluge::model::RecordOperation outer{*f.song, deluge::model::RenderHold::None};
			const deluge::model::RecordOperation inner{*f.song};
		}
		expect(deluge::model::held_record_operations() - held).to_equal(1u);
	});

	it("stages the table for the batch at an unheld end", _ {
		spec::SongFixture f = kit_of_three();
		const History history;
		const uint32_t swaps = deluge::model::tracks_direct_swaps();
		deluge::edits::AddNoteRow add{deluge::project::ClipId{f.clip->id()}, 0, std::nullopt,
		                              std::nullopt, std::nullopt};
		expect(in_a_step(f, add)).to_equal(Error::NONE);
		expect(deluge::model::tracks_direct_swaps() - swaps).to_equal(0u);
	});

	it("remakes a row with no set of its own with no lanes", _ {
		const History history;
		NoteRowId a{0};
		NoteRowId b{0};
		spec::SongFixture f = slot_taken_twice(a, b);
		expect(undo()).to_be_true();
		NoteRow* row = row_with_id(*f.clip, b);
		expect(row).not_().to_be_null();
		if (row == nullptr) {
			return;
		}
		expect(row->params().getExpressionParamSet()).to_be_null();
	});

	it("remakes an earlier row with its own lanes", _ {
		namespace ne = deluge::ui::test::note_expression;
		const History history;
		NoteRowId a{0};
		NoteRowId b{0};
		spec::SongFixture f = slot_taken_twice(a, b);
		expect(undo()).to_be_true();
		expect(undo()).to_be_true();
		expect(undo()).to_be_true();
		expect(row_with_id(*f.clip, a)).not_().to_be_null();
		const deluge::project::NoteRowAddress row{.clip = deluge::project::ClipId{f.clip->id()}, .row = a};
		expect(ne::expression_at(row, ne::kPressure, 12)).to_equal(ne::stored(100));
	});

	it("redoes a row's add with its slot clear", _ {
		const History history;
		NoteRowId a{0};
		NoteRowId b{0};
		spec::SongFixture f = slot_taken_twice(a, b);
		expect(undo()).to_be_true();
		expect(undo()).to_be_true();
		expect(undo()).to_be_true();
		expect(redo()).to_be_true();
		expect(redo()).to_be_true();
		NoteRow* row = row_with_id(*f.clip, b);
		expect(row).not_().to_be_null();
		if (row == nullptr) {
			return;
		}
		expect(row->params().getExpressionParamSet()).to_be_null();
	});

	it("keeps the lanes of a live row on a relink into its slot", _ {
		namespace ne = deluge::ui::test::note_expression;
		spec::SongFixture f = kit_of_three();
		const History history;
		const deluge::project::NoteRowAddress row = address_of_row(f, 1);
		ne::set_expression(row, ne::kPressure, 0, 24, ne::stored(100));
		deluge::edits::SetNoteRowKitRow relink{row.clip, *f.clip->noteRows[2].row_id(),
		                                       f.clip->noteRows[1].doc_kit_row()};
		expect(in_a_step(f, relink)).to_equal(Error::NONE);
		expect(ne::expression_at(row, ne::kPressure, 12)).to_equal(ne::stored(100));
	});

	it("remakes a relinked row with its own lanes", _ {
		namespace ne = deluge::ui::test::note_expression;
		SoundDrum* played = nullptr;
		SoundDrum* spare = nullptr;
		spec::SongFixture f = sound_kit_with_spare(played, spare);
		const History history;
		const NoteRowId id = *f.clip->getNoteRowForDrum(played)->row_id();
		const deluge::project::NoteRowAddress row{.clip = deluge::project::ClipId{f.clip->id()}, .row = id};
		ne::set_expression(row, ne::kPressure, 0, 24, ne::stored(100));
		deluge::edits::SetNoteRowKitRow relink{row.clip, id, deluge::project::KitRowId{*spare->id()}};
		static_cast<void>(in_a_step(f, relink));
		deluge::edits::RemoveNoteRow remove{row.clip, id};
		static_cast<void>(in_a_step(f, remove));
		expect(undo()).to_be_true();
		expect(row_with_id(*f.clip, id)).not_().to_be_null();
		expect(ne::expression_at(row, ne::kPressure, 12)).to_equal(ne::stored(100));
	});
});
// clang-format on

DELUGE_SPEC(kit_row_records_spec, kit_row_records)
