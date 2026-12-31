// A kit clip's rows as records: which rows it has and their order, read and put back through the song's row access.

#include "definitions_cxx.hpp"
#include "gui/ui/ui.h"
#include "gui/views/session_root.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/consequence/consequence.h"
#include "model/consequence/consequence_edit.h"
#include "model/drum/gate_drum.h"
#include "model/edits/edit.h"
#include "model/edits/kit_row_edits.h"
#include "model/edits/record_pairs.h"
#include "model/edits/reversible_edit.h"
#include "model/instrument/kit.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "project/capture_stores.h"
#include "project/doc_drum.h"
#include "project/lane_write_scope.h"
#include "project/note.h"
#include "project/note_address.h"
#include "project/shared.h"
#include "project/topology/ids.h"

#include "support/note_expression.h"
#include "support/song_fixture.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.project.row_order;

using namespace deluge::ui::scenes;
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
		changeRootUI(&sessionView);
		actionLogger.deleteAllLogs();
	}
	History(const History&) = delete;
	History& operator=(const History&) = delete;
	~History() {
		actionLogger.deleteAllLogs();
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
});
// clang-format on

DELUGE_SPEC(kit_row_records_spec, kit_row_records)
