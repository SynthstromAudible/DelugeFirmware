/// @file
/// @brief `bind::NoteRowEdits`: the host's port on the live instrument clip view's songs, each edit's result
///        asserted on its rows' notes, lengths, undo steps and popups. The view's own encoder arms call this port, so
///        the comparison with legacy is the frozen oracle's (`clip_note_edits_differential_spec`).
///
/// The synth song's rows with notes are on pad rows 1, 3 and 5 (`ne::kNoteRows`); pad row 2 shows a pitch with no row.
/// The kit song's three drums are on pad rows 0 to 2.

#include "board_layout.hpp"
#include "gui/ui/note_edit_seam.h"
#include "gui/ui/shell_host/audition_voices.h"
#include "gui/ui/shell_host/note_edits.h"
#include "gui/ui/shell_host/note_row_edits.h"
#include "gui/ui/shell_host/note_writes.h"
#include "modulation/action/action_type.h"
#include "project/clip_address.h"
#include "project/iterance.h"
#include "project/note_address.h"
#include "project/note_params.h"
#include "project/note_probability.h"
#include "project/topology/ids.h"
#include "ui/scenes/bind/ports/note_row_edits.h"
#include "ui/scenes/bind/ports/note_writes.h"
#include "ui/scenes/instrument_clip/instrument_clip_scene.h"

#include "definitions_cxx.hpp"
#include "gui/views/instrument_clip_root.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/model_stack.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/song.h"

#include "support/differential/differential.h"
#include "support/host_note_turns.h"
#include "support/note_edit_fakes.h"
#include "support/note_edit_rig.h"
#include "support/root_input.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <initializer_list>
#include <optional>
#include <stdio.h>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "ui/shell/profile.h"
#include "ui/widgets/core/input.h"

#include "board_layout.hpp"
#include "modulation/action/action_type.h"
#include "project/note_address.h"
#include "project/topology/ids.h"
#include <cstdint>
#include <variant>

#include "ui/scenes/services/row_edit_notices.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.music.western;

namespace diff = deluge::ui::test::differential;
namespace ne = deluge::ui::test::note_edit;
namespace project = deluge::project;
using deluge::ui::scenes::spec::RecordingNoteRowEdits;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;
using diff::Step;

namespace {

/// @brief The host's row edits as a scene takes them: each then says what it read, through the scenes' presenter.
namespace said {
namespace services = deluge::ui::scenes::services;
using deluge::ui::scenes::bind::EventsTurn;
using deluge::ui::scenes::bind::RowEditRead;

RowEditRead<int32_t> change_length(project::RowAddress row, int32_t offset) {
	RowEditRead<int32_t> read =
	    deluge::gui::shell_host::note_row_edits().change_length(row, offset, deluge::gui::ui::note_edit::now_ms());
	services::show_row_steps(read);
	return read;
}
RowEditRead<int32_t> rotate(project::RowAddress row, int32_t offset) {
	RowEditRead<int32_t> read = deluge::gui::shell_host::note_row_edits().rotate(row, offset);
	services::show_rotation(read);
	return read;
}
RowEditRead<EventsTurn> change_euclidean_events(project::RowAddress row, int32_t offset) {
	RowEditRead<EventsTurn> read = deluge::gui::shell_host::note_row_edits().change_euclidean_events(row, offset);
	services::show_events(read);
	return read;
}
RowEditRead<int32_t> change_note_repeat(project::RowAddress row, int32_t offset) {
	RowEditRead<int32_t> read = deluge::gui::shell_host::note_row_edits().change_note_repeat(row, offset);
	services::show_note_repeats(read);
	return read;
}
std::optional<project::NoteRowAddress> create_row(project::PitchRow at) {
	return services::made_row(deluge::gui::shell_host::note_row_edits().create_row(at));
}
} // namespace said

/// @brief The audition column.
constexpr uint8_t kAudition = kDisplayWidth + 1;
/// @brief The mute column.
constexpr uint8_t kMute = kDisplayWidth;
/// @brief The synth song's pad row whose row has notes at squares 2, 3 and 14.
constexpr uint8_t kRow = 1;
/// @brief The synth song's pad row that shows a pitch with no row.
constexpr uint8_t kEmptyPitch = 2;

/// @brief The selected row, which the audition held on its pad row named.
project::RowAddress selected() {
	return deluge::gui::ui::note_edit::selected_row().value_or(project::RowAddress{});
}

/// @brief The row on pad row @p y of the current clip, by its address.
project::NoteRowAddress address_at(uint8_t y) {
	InstrumentClip* clip = getCurrentInstrumentClip();
	const NoteRow* row = clip->getNoteRowOnScreen(y, currentSong);
	return row != nullptr ? deluge::bridge::address_of(*clip, *row).value_or(project::NoteRowAddress{})
	                      : project::NoteRowAddress{};
}

/// @return The newest undo step's type, as a number; none for an empty log.
std::optional<int32_t> newest_step_type() {
	const Action* newest = actionLogger.firstAction[BEFORE];
	return newest != nullptr ? std::optional{static_cast<int32_t>(newest->type)} : std::nullopt;
}

/// @return The clip view's square, in ticks.
int32_t square() {
	return static_cast<int32_t>(currentSong->persistentView.xZoom[NAVIGATION_CLIP]);
}

/// @return @p row's notes' positions, in ticks.
std::vector<int32_t> positions(const NoteRow* row) {
	std::vector<int32_t> out;
	if (row != nullptr) {
		for (const Note& note : row->notes) {
			out.push_back(note.pos);
		}
	}
	return out;
}

/// @return The starts of the squares @p at, in ticks.
std::vector<int32_t> squares(std::initializer_list<int32_t> at) {
	std::vector<int32_t> out;
	for (const int32_t x : at) {
		out.push_back(x * square());
	}
	return out;
}

/// @brief The current clip.
project::ClipAddress current_clip() {
	return {.clip_id = getCurrentInstrumentClip()->id()};
}

/// @brief The lowest pad row of the current clip whose pitch has an out-of-scale pitch a semitone above it, in a key
///        with two semitones between the two pad rows there.
uint8_t row_below_a_gap() {
	InstrumentClip* clip = getCurrentInstrumentClip();
	uint8_t y = 0;
	while (y < kDisplayHeight - 1
	       && clip->getYNoteFromYDisplay(y + 1, currentSong) - clip->getYNoteFromYDisplay(y, currentSong) != 2) {
		++y;
	}
	return y;
}

/// @brief A row of the current clip made for @p pitch, with a square-long note at each of @p squares.
project::NoteRowAddress add_row(int32_t pitch, std::initializer_list<int32_t> squares) {
	InstrumentClip* clip = getCurrentInstrumentClip();
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = currentSong->setupModelStackWithCurrentClip(memory);
	const auto square = static_cast<int32_t>(currentSong->persistentView.xZoom[NAVIGATION_CLIP]);
	ModelStackWithNoteRow* made = clip->getOrCreateNoteRowForYNote(pitch, stack);
	for (const int32_t x : squares) {
		(void)made->getNoteRow()->attemptNoteAdd(x * square, square, 64, project::kProbabilityValueCount,
		                                         project::Iterance{}, std::to_underlying(project::FillMode::OFF), made);
	}
	return deluge::bridge::address_of(*clip, *made->getNoteRow()).value_or(project::NoteRowAddress{});
}

/// @brief How many of the current clip's rows are for @p pitch.
int64_t rows_for(int32_t pitch) {
	const auto& rows = getCurrentInstrumentClip()->noteRows;
	return std::ranges::count_if(rows, [&](const NoteRow& row) { return row.y() == pitch; });
}

/// @brief Whether every row of the current clip is for a pitch of its own.
bool no_two_rows_share_a_pitch() {
	std::vector<int32_t> pitches;
	for (const NoteRow& row : getCurrentInstrumentClip()->noteRows) {
		pitches.push_back(row.y());
	}
	std::ranges::sort(pitches);
	return std::ranges::adjacent_find(pitches) == pitches.end();
}

/// @brief The pad row the song's key draws @p pitch on, from the accidental display's ranges: the pad row whose pitch
///        is @p pitch, or whose hidden pitches hold it; none when no pad row on screen does.
std::optional<int32_t> drawn_on(int32_t pitch) {
	InstrumentClip* clip = getCurrentInstrumentClip();
	const deluge::music::western::SpelledKey key{currentSong->project.scale.key};
	for (int32_t y = 0; y < kDisplayHeight; ++y) {
		const int32_t shown = clip->getYNoteFromYDisplay(y, currentSong);
		const std::optional<deluge::music::western::PitchRange> hidden =
		    deluge::music::western::hidden_pitches(key, shown);
		if (shown == pitch || (hidden.has_value() && hidden->first <= pitch && pitch <= hidden->last)) {
			return y;
		}
	}
	return std::nullopt;
}

} // namespace

// clang-format off
describe note_row_edits_group("scenes::bind NoteRowEdits, the host's port over the instrument clip view's row edits", $ {
	it("shortens the auditioned row by a square a turn, trimming the note past its end, in one step", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::pad(kAudition, kRow, true)});
		const NoteRow* row = deluge::bridge::row_at(*currentSong, address_at(kRow));
		expect(positions(row)).to_equal(squares({2, 3, 14}));

		(void)said::change_length(selected(), -1);
		(void)said::change_length(selected(), -1);

		expect(row->loopLengthIfIndependent()).to_equal(14 * square());
		expect(positions(row)).to_equal(squares({2, 3}));
		expect(ne::undo_steps()).to_equal(1);
		expect(newest_step_type()).to_equal(std::optional{static_cast<int32_t>(ActionType::NOTEROW_LENGTH_EDIT)});
	});

	it("brings back the note a shortening trimmed when the same held turn lengthens again, still one step", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::pad(kAudition, kRow, true)});
		const NoteRow* row = deluge::bridge::row_at(*currentSong, address_at(kRow));

		(void)said::change_length(selected(), -1);
		(void)said::change_length(selected(), -1);
		(void)said::change_length(selected(), 1);

		expect(row->loopLengthIfIndependent()).to_equal(15 * square());
		expect(positions(row)).to_equal(squares({2, 3, 14}));
		expect(ne::undo_steps()).to_equal(1);
		expect(newest_step_type()).to_equal(std::optional{static_cast<int32_t>(ActionType::NOTEROW_LENGTH_EDIT)});
	});

	it("makes a pitch's row to change its length", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::pad(kAudition, kEmptyPitch, true)});
		InstrumentClip* clip = getCurrentInstrumentClip();
		const auto pitch = static_cast<int16_t>(clip->getYNoteFromYDisplay(kEmptyPitch, currentSong));
		const auto rows = std::ssize(clip->noteRows);
		expect(std::holds_alternative<project::PitchRow>(selected())).to_be_true();

		(void)said::change_length(selected(), -1);
		(void)said::change_length(selected(), -1);

		expect(std::ssize(clip->noteRows)).to_equal(rows + 1);
		const NoteRow* made = clip->getNoteRowForYNote(pitch);
		expect(made).not_().to_be_null();
		if (made != nullptr) {
			expect(made->loopLengthIfIndependent()).to_equal(14 * square());
			expect(std::ssize(made->notes)).to_equal(0);
		}
		// the selection names the made row now
		expect(std::holds_alternative<project::NoteRowAddress>(selected())).to_be_true();
	});

	it("shortens a kit row as a melodic one", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin({Step::pad(kAudition, 0, true)});
		const NoteRow* row = deluge::bridge::row_at(*currentSong, address_at(0));

		(void)said::change_length(selected(), -1);

		expect(row->loopLengthIfIndependent()).to_equal(15 * square());
		expect(newest_step_type()).to_equal(std::optional{static_cast<int32_t>(ActionType::NOTEROW_LENGTH_EDIT)});
	});

	it("rotates the auditioned row's notes a square, and says which way", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::pad(kAudition, kRow, true), Step::press(ButtonId::XEnc, true)});
		(void)run.popups();
		const NoteRow* row = deluge::bridge::row_at(*currentSong, address_at(kRow));

		expect(said::rotate(selected(), 1)).to_equal(deluge::ui::scenes::bind::RowEditRead<int32_t>{1});

		expect(positions(row)).to_equal(squares({3, 4, 15}));
		expect(newest_step_type()).to_equal(std::optional{static_cast<int32_t>(ActionType::NOTEROW_HORIZONTAL_SHIFT)});
		expect(run.popups()).to_equal(std::vector<std::string>{"popup: Rotated right"});
	});

	it("shows only the direction for a pitch with no row", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::pad(kAudition, kEmptyPitch, true), Step::press(ButtonId::XEnc, true)});
		(void)run.popups();
		const std::string before = ne::model_digest();

		(void)said::rotate(selected(), -1);

		expect(ne::model_digest()).to_equal(before);
		expect(run.popups()).to_equal(std::vector<std::string>{"popup: Rotated left"});
	});

	it("spreads the auditioned row's notes over its squares for more Euclidean events", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::pad(kAudition, kRow, true), Step::press(ButtonId::YEnc, true)});
		(void)run.popups();
		const NoteRow* row = deluge::bridge::row_at(*currentSong, address_at(kRow));

		(void)said::change_euclidean_events(selected(), 3);

		// six events over sixteen squares, each at the square `n * 16 / 6` rounds down to
		expect(positions(row)).to_equal(squares({0, 2, 5, 8, 10, 13}));
		expect(newest_step_type()).to_equal(std::optional{static_cast<int32_t>(ActionType::EUCLIDEAN_NUM_EVENTS_EDIT)});
		expect(run.popups()).to_equal(std::vector<std::string>{"popup: Events: 6 of 16"});
	});

	it("shows the auditioned row's Euclidean count for no change, as the encoder's press does", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::pad(kAudition, kRow, true)});
		(void)run.popups();
		const std::string before = ne::model_digest();

		(void)said::change_euclidean_events(selected(), 0);

		expect(ne::model_digest()).to_equal(before);
		expect(run.popups()).to_equal(std::vector<std::string>{"popup: Events: 3 of 16"});
	});

	it("shows the held note's repeat count for no change, as the encoder's press does", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::pad(2, kRow, true)});
		(void)run.popups();
		const std::string before = ne::model_digest();

		(void)said::change_note_repeat(address_at(kRow), 0);

		expect(ne::model_digest()).to_equal(before);
		expect(run.popups()).to_equal(std::vector<std::string>{"popup: Note repeats: 1"});
	});

	it("splits the held note's square into repeats", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::pad(2, kRow, true), Step::press(ButtonId::YEnc, true)});
		(void)run.popups();
		const NoteRow* row = deluge::bridge::row_at(*currentSong, address_at(kRow));

		(void)said::change_note_repeat(address_at(kRow), 1);

		expect(positions(row)).to_equal(std::vector<int32_t>{2 * square(), 2 * square() + square() / 2, 3 * square(),
		                                                     14 * square()});
		expect(newest_step_type()).to_equal(std::optional{static_cast<int32_t>(ActionType::NOTE_REPEAT_EDIT)});
		expect(run.popups()).to_equal(std::vector<std::string>{"popup: Note repeats: 2"});
	});

	it("leaves a note held on another row alone", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::pad(2, kRow, true), Step::press(ButtonId::YEnc, true)});
		const std::string before = ne::model_digest();

		(void)said::change_note_repeat(address_at(3), 1);

		expect(ne::model_digest()).to_equal(before);
	});

	it("changes no repeats with two notes held", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::pad(2, kRow, true), Step::pad(5, 3, true), Step::press(ButtonId::YEnc, true)});
		(void)run.popups();
		const std::string before = ne::model_digest();

		(void)said::change_note_repeat(address_at(kRow), 1);

		expect(ne::model_digest()).to_equal(before);
		expect(run.popups().empty()).to_be_true();
	});

	it("makes a melodic pitch's row, as the note editor's empty pitch makes it, and answers its address", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		InstrumentClip* clip = getCurrentInstrumentClip();
		const auto pitch = static_cast<int16_t>(clip->getYNoteFromYDisplay(kEmptyPitch, currentSong));
		const auto rows = std::ssize(clip->noteRows);
		const std::string before = ne::model_digest();

		const std::optional<project::NoteRowAddress> made = said::create_row(
		    {.clip = project::ClipId{clip->id()}, .pitch = pitch});

		expect(made.has_value()).to_be_true();
		expect(std::ssize(clip->noteRows)).to_equal(rows + 1);
		if (made.has_value()) {
			const NoteRow* row = deluge::bridge::row_at(*currentSong, *made);
			expect(row).not_().to_be_null();
			if (row != nullptr) {
				expect(static_cast<int32_t>(row->y())).to_equal(static_cast<int32_t>(pitch));
				expect(std::ssize(row->notes)).to_equal(0);
			}
		}
		// a row made in place, as a press on the pitch makes it: no undo step
		expect(ne::undo_steps()).to_equal(0);
		expect(ne::model_digest()).not_().to_equal(before);
	});

	it("answers the row a pitch already has, making none", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		InstrumentClip* clip = getCurrentInstrumentClip();
		const auto pitch = static_cast<int16_t>(clip->getYNoteFromYDisplay(kRow, currentSong));
		const std::string before = ne::model_digest();

		const std::optional<project::NoteRowAddress> made = said::create_row(
		    {.clip = project::ClipId{clip->id()}, .pitch = pitch});

		expect(made).to_equal(std::optional{address_at(kRow)});
		expect(ne::model_digest()).to_equal(before);
	});

	it("refuses a row for a pitch of another clip, or of a kit", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		InstrumentClip* clip = getCurrentInstrumentClip();
		const std::string before = ne::model_digest();

		expect(said::create_row({.clip = project::ClipId{clip->id() + 1000}, .pitch = 64})
		           .has_value())
		    .to_be_false();
		expect(ne::model_digest()).to_equal(before);

		ne::TwinRun kit{ne::SongKind::KIT};
		kit.begin();
		const std::string kit_before = ne::model_digest();
		expect(said::create_row({.clip = project::ClipId{getCurrentInstrumentClip()->id()}, .pitch = 64})
		           .has_value())
		    .to_be_false();
		expect(ne::model_digest()).to_equal(kit_before);
	});

	it("toggles a row's mute", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		const NoteRow* row = deluge::bridge::row_at(*currentSong, address_at(kRow));
		expect(row->muted()).to_be_false();

		deluge::gui::shell_host::note_row_edits().mute_pad(address_at(kRow));
		expect(row->muted()).to_be_true();
		deluge::gui::shell_host::note_row_edits().mute_pad(address_at(kRow));
		expect(row->muted()).to_be_false();
	});

	it("deselects a kit's drum for a pad row with no row, as its mute pad does", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin({Step::pad(kAudition, 1, true), Step::pad(kAudition, 1, false)});
		expect(ne::ui_digest()).not_().to_contain(std::string{"drum=-"});

		deluge::gui::shell_host::note_row_edits().mute_pad(deluge::gui::shell_host::shown_row_address(5));

		expect(ne::ui_digest()).to_contain(std::string{"drum=-"});
	});

	it("mutes a kit row and selects its drum, and the view's mute pad press does the same", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin({Step::pad(kAudition, 1, true), Step::pad(kAudition, 1, false)});
		const NoteRow* row = getCurrentInstrumentClip()->getNoteRowOnScreen(1, currentSong);
		expect(row).not_().to_be_null();
		expect(row->muted()).to_be_false();

		(void)deluge::ui::test::root_input::pad(kDisplayWidth, 1, 64);
		(void)deluge::ui::test::root_input::pad(kDisplayWidth, 1, 0);
		expect(row->muted()).to_be_true();
		expect(ne::ui_digest()).not_().to_contain(std::string{"drum=-"});

		deluge::gui::shell_host::note_row_edits().mute_pad(deluge::gui::shell_host::shown_row_address(1));
		expect(row->muted()).to_be_false();
	});

	it("scrolls the clip's rows by the rows asked", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		InstrumentClip* clip = getCurrentInstrumentClip();
		const int32_t scroll = clip->yScroll;
		const std::string before = ne::model_digest();

		deluge::gui::shell_host::note_row_edits().scroll_rows(current_clip(), 1);

		expect(clip->yScroll).to_equal(scroll + 1);
		expect(ne::model_digest()).not_().to_equal(before); // every row's y on screen moved
	});

	it("rotates, mutes and counts a row scrolled off screen", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		const project::NoteRowAddress off = address_at(kRow);
		deluge::gui::shell_host::note_row_edits().scroll_rows(current_clip(), 4); // the row is now below the screen
		NoteRow* row = deluge::bridge::row_at(*currentSong, off);
		const int32_t first = row->notes.tryGet(0)->pos;
		const uint32_t square = currentSong->persistentView.xZoom[NAVIGATION_CLIP];
		(void)run.popups();

		(void)said::rotate(off, 1);
		deluge::gui::shell_host::note_row_edits().mute_pad(off);
		(void)said::change_euclidean_events(off, 0);

		expect(row->notes.tryGet(0)->pos).to_equal(first + static_cast<int32_t>(square));
		expect(row->muted()).to_be_true();
		const std::vector<std::string> popups = run.popups();
		expect(popups.empty()).to_be_false();
		if (!popups.empty()) {
			expect(popups.back().starts_with("popup: Events: 3 of")).to_be_true();
		}
	});

	it("rotates, mutes and counts a hidden accidental's own row, not the row in the scale it hides behind", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		InstrumentClip* clip = getCurrentInstrumentClip();
		expect(clip->isScaleModeClip()).to_be_true();
		const int32_t in_scale = clip->getYNoteFromYDisplay(row_below_a_gap(), currentSong);
		const uint32_t square = currentSong->persistentView.xZoom[NAVIGATION_CLIP];
		const project::NoteRowAddress scale_row = add_row(in_scale, {4, 6});
		const project::NoteRowAddress accidental = add_row(in_scale + 1, {8});
		NoteRow* hidden = deluge::bridge::row_at(*currentSong, accidental);
		NoteRow* shown = deluge::bridge::row_at(*currentSong, scale_row);
		(void)run.popups();

		(void)said::rotate(accidental, 1);
		deluge::gui::shell_host::note_row_edits().mute_pad(accidental);
		(void)said::change_euclidean_events(accidental, 0);

		expect(hidden->notes.tryGet(0)->pos).to_equal(9 * static_cast<int32_t>(square));
		expect(shown->notes.tryGet(0)->pos).to_equal(4 * static_cast<int32_t>(square));
		expect(hidden->muted()).to_be_true();
		expect(shown->muted()).to_be_false();
		const std::vector<std::string> popups = run.popups();
		expect(popups.empty()).to_be_false();
		if (!popups.empty()) {
			expect(popups.back().starts_with("popup: Events: 1 of")).to_be_true();
		}
	});

	// A hidden accidental's pitch with no row, whose in-scale pad row below already has one: each write that makes the
	// pitch's row makes exactly one, at that pitch, and leaves the in-scale row as it was.
	it("places a note on a hidden accidental's pitch in a new row of its own, beside the in-scale row's", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		InstrumentClip* clip = getCurrentInstrumentClip();
		const int32_t in_scale = clip->getYNoteFromYDisplay(row_below_a_gap(), currentSong);
		(void)add_row(in_scale, {4});
		const auto rows = std::ssize(clip->noteRows);

		const auto placed = deluge::gui::shell_host::note_writes().place(
		    project::PitchRow{.clip = project::ClipId{clip->id()}, .pitch = static_cast<int16_t>(in_scale + 1)},
		    6 * currentSong->persistentView.xZoom[NAVIGATION_CLIP], currentSong->persistentView.xZoom[NAVIGATION_CLIP]);

		expect(placed.has_value()).to_be_true();
		expect(std::ssize(clip->noteRows)).to_equal(rows + 1);
		expect(rows_for(in_scale)).to_equal(int64_t{1});
		expect(rows_for(in_scale + 1)).to_equal(int64_t{1});
		expect(no_two_rows_share_a_pitch()).to_be_true();
		const NoteRow* own = clip->getNoteRowForYNote(in_scale + 1);
		expect(own).not_().to_be_null();
		if (own != nullptr) {
			expect(std::ssize(own->notes)).to_equal(1);
		}
		const NoteRow* below = clip->getNoteRowForYNote(in_scale);
		expect(std::ssize(below->notes)).to_equal(1);
	});

	it("changes a hidden accidental's row probability in a new row of its own, beside the in-scale row's", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		InstrumentClip* clip = getCurrentInstrumentClip();
		const int32_t in_scale = clip->getYNoteFromYDisplay(row_below_a_gap(), currentSong);
		(void)add_row(in_scale, {4});
		const auto rows = std::ssize(clip->noteRows);
		const int32_t below_probability = clip->getNoteRowForYNote(in_scale)->probabilityValue;

		// the first turn shows the value, the second changes it
		for (int turn = 0; turn < 2; ++turn) {
			deluge::ui::scenes::spec::turn_row(
			    project::PitchRow{.clip = project::ClipId{clip->id()}, .pitch = static_cast<int16_t>(in_scale + 1)},
			    {.param = project::RowParam::PROBABILITY, .offset = -1});
		}

		expect(std::ssize(clip->noteRows)).to_equal(rows + 1);
		expect(rows_for(in_scale)).to_equal(int64_t{1});
		expect(rows_for(in_scale + 1)).to_equal(int64_t{1});
		expect(no_two_rows_share_a_pitch()).to_be_true();
		const NoteRow* own = clip->getNoteRowForYNote(in_scale + 1);
		expect(own).not_().to_be_null();
		if (own != nullptr) {
			expect(own->probabilityValue & 127).to_equal((below_probability & 127) - 1);
		}
		expect(clip->getNoteRowForYNote(in_scale)->probabilityValue).to_equal(below_probability);
	});

	it("mutes a hidden accidental's pitch in a new row of its own, beside the in-scale row's", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		InstrumentClip* clip = getCurrentInstrumentClip();
		const int32_t in_scale = clip->getYNoteFromYDisplay(row_below_a_gap(), currentSong);
		(void)add_row(in_scale, {4});
		const auto rows = std::ssize(clip->noteRows);

		deluge::gui::shell_host::note_row_edits().mute_pad(
		    project::PitchRow{.clip = project::ClipId{clip->id()}, .pitch = static_cast<int16_t>(in_scale + 1)});

		expect(std::ssize(clip->noteRows)).to_equal(rows + 1);
		expect(rows_for(in_scale)).to_equal(int64_t{1});
		expect(rows_for(in_scale + 1)).to_equal(int64_t{1});
		expect(no_two_rows_share_a_pitch()).to_be_true();
		const NoteRow* own = clip->getNoteRowForYNote(in_scale + 1);
		expect(own).not_().to_be_null();
		if (own != nullptr) {
			expect(own->muted()).to_be_true();
		}
		expect(clip->getNoteRowForYNote(in_scale)->muted()).to_be_false();
	});

	it("answers a hidden accidental's pad row as the in-scale row it is drawn on, in a sharp and a flat key", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		InstrumentClip* clip = getCurrentInstrumentClip();
		deluge::music::Key& key = currentSong->project.scale.key;
		const int16_t root = key.root;
		for (const bool flats : {false, true}) {
			// the first root, from the song's, in the spelling wanted
			for (int16_t r = root; r < root + 12; ++r) {
				key.root = r;
				if (deluge::music::western::prefers_flats(key) == flats) {
					break;
				}
			}
			expect(deluge::music::western::prefers_flats(key)).to_equal(flats);
			const uint8_t y = row_below_a_gap();
			const auto accidental = static_cast<int16_t>(clip->getYNoteFromYDisplay(y, currentSong) + 1);
			const project::PitchRow pitch{.clip = project::ClipId{clip->id()}, .pitch = accidental};
			const std::optional<int32_t> expected = drawn_on(accidental);
			expect(expected).to_equal(std::optional<int32_t>{flats ? y + 1 : y});

			expect(deluge::gui::shell_host::row_display_y(pitch)).to_equal(expected);
			const project::NoteRowAddress own = add_row(accidental, {8});
			expect(deluge::gui::shell_host::row_display_y(own)).to_equal(expected);
		}
		key.root = root;
	});

	// A run of turns that comes back to where it began keeps its step, whose undo changes nothing: BACK then undoes
	// that step, not the edit made before it.
	it("keeps the length step of a run that returns to its start, the row as it was", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		const std::string before = ne::clip_digest(*getCurrentInstrumentClip());

		// The screen slides to the row's new end; the turn back comes once it is there.
		run.feed({Step::pad(kAudition, kRow, true), Step::turn(EncoderRole::Horizontal, 1)});
		deluge::ui::scenes::instrument_clip::instrument_clip_scene().finish_slides();
		run.feed({Step::turn(EncoderRole::Horizontal, -1), Step::pad(kAudition, kRow, false)});

		expect(ne::undo_steps()).to_equal(1);
		expect(newest_step_type()).to_equal(std::optional{static_cast<int32_t>(ActionType::NOTEROW_LENGTH_EDIT)});
		expect(ne::clip_digest(*getCurrentInstrumentClip())).to_equal(before);
	});

	// `main` takes a length turn only while auditioning is its one UI mode, which the scroll to the row's end is not.
	it("leaves a row's length alone for a turn while the screen slides to the row's end", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();

		run.feed({Step::pad(kAudition, kRow, true), Step::turn(EncoderRole::Horizontal, 1)});
		const std::string lengthened = ne::clip_digest(*getCurrentInstrumentClip());
		expect(deluge::ui::scenes::instrument_clip::instrument_clip_scene().sliding()).to_equal(true);
		run.feed({Step::turn(EncoderRole::Horizontal, 1), Step::pad(kAudition, kRow, false)});

		expect(ne::clip_digest(*getCurrentInstrumentClip())).to_equal(lengthened);
	});

	it("keeps the rotation step of a run that returns to its start, the row as it was", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		const std::string before = ne::clip_digest(*getCurrentInstrumentClip());

		run.feed({Step::pad(kAudition, kRow, true), Step::press(ButtonId::XEnc, true),
		          Step::turn(EncoderRole::Horizontal, 1), Step::turn(EncoderRole::Horizontal, -1),
		          Step::press(ButtonId::XEnc, false), Step::pad(kAudition, kRow, false)});

		expect(ne::undo_steps()).to_equal(1);
		expect(newest_step_type()).to_equal(std::optional{static_cast<int32_t>(ActionType::NOTEROW_HORIZONTAL_SHIFT)});
		expect(ne::clip_digest(*getCurrentInstrumentClip())).to_equal(before);
	});

	// The host builds each row edit, the mute pad's included, from the row's address and its Edit, so its object names
	// no instrument clip view member: the clip screen's movements come through the clip root's `instrumentClip*` calls.
	it("links against no instrument clip view member", _ {
		const std::string object = std::string{DELUGE_APP_OBJECT_DIR} + "/gui/ui/shell_host/note_row_edits.cpp.o";
		expect(std::filesystem::exists(object)).to_be_true(object + " is built");
		std::vector<std::string> members;
		if (FILE* nm = popen(("nm -C '" + object + "'").c_str(), "r"); nm != nullptr) {
			std::array<char, 512> line{};
			while (fgets(line.data(), static_cast<int>(line.size()), nm) != nullptr) {
				const std::string text{line.data()};
				if (const size_t at = text.find("InstrumentClipView::"); at != std::string::npos) {
					members.push_back(text.substr(at, text.find('(', at) - at));
				}
			}
			pclose(nm);
		}
		expect(members).to_equal(std::vector<std::string>{});
	});

	// A held run of Euclidean or repeat turns cancels its step only where a turn reverses the last turn the step
	// recorded, one recorded turn at a time; a run that comes back to its start by turns of other sizes keeps it.
	it("keeps the Euclidean step of a run back at its start by turns of other sizes", _ {
		for (const std::vector<int8_t>& turns : {std::vector<int8_t>{1, 1, -2}, std::vector<int8_t>{2, -1, -1}}) {
			ne::TwinRun run{ne::SongKind::SYNTH};
			run.begin({Step::pad(kAudition, kRow, true), Step::press(ButtonId::YEnc, true)});
			const NoteRow* row = deluge::bridge::row_at(*currentSong, address_at(kRow));
			for (const int8_t turn : turns) {
				run.feed({Step::turn(EncoderRole::Vertical, turn)});
			}

			expect(ne::undo_steps()).to_equal(1);
			expect(newest_step_type())
			    .to_equal(std::optional{static_cast<int32_t>(ActionType::EUCLIDEAN_NUM_EVENTS_EDIT)});
			expect(std::ssize(row->notes)).to_equal(3);
		}
	});

	it("cancels the Euclidean step where turns reverse the turns it recorded", _ {
		// +2 then -2 reverses the one recorded turn; +1, +2, -2, -2 reverses the +2 and then, the step still taking
		// its last recorded turn for +2, the +1
		for (const std::vector<int8_t>& turns : {std::vector<int8_t>{2, -2}, std::vector<int8_t>{1, 2, -2, -2}}) {
			ne::TwinRun run{ne::SongKind::SYNTH};
			run.begin({Step::pad(kAudition, kRow, true), Step::press(ButtonId::YEnc, true)});
			const NoteRow* row = deluge::bridge::row_at(*currentSong, address_at(kRow));
			for (const int8_t turn : turns) {
				run.feed({Step::turn(EncoderRole::Vertical, turn)});
			}

			expect(ne::undo_steps()).to_equal(0);
			expect(positions(row)).to_equal(squares({2, 3, 14}));
		}
	});

	it("keeps the note-repeat step of a run back at its start by turns of other sizes, and cancels on a reverse", _ {
		for (const auto& [turns, steps] : {std::pair{std::vector<int8_t>{1, 1, -2}, 1},
		                                   std::pair{std::vector<int8_t>{2, -1, -1}, 1},
		                                   std::pair{std::vector<int8_t>{2, -2}, 0}}) {
			ne::TwinRun run{ne::SongKind::SYNTH};
			run.begin({Step::pad(2, kRow, true), Step::press(ButtonId::YEnc, true)});
			const NoteRow* row = deluge::bridge::row_at(*currentSong, address_at(kRow));
			const int32_t before = ne::undo_steps(); // the press's own
			for (const int8_t turn : turns) {
				run.feed({Step::turn(EncoderRole::Vertical, turn)});
			}

			expect(ne::undo_steps()).to_equal(before + steps);
			expect(positions(row)).to_equal(squares({2, 3, 14}));
		}
	});

	// Each square's repeat turns are a run of their own: a turn on another square never reverses this one's.
	it("keeps each square's repeat runs apart", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		const NoteRow* row = deluge::bridge::row_at(*currentSong, address_at(kRow));
		const auto repeat_turn = [&](uint8_t x, int8_t turn) {
			// held past a tap, so the release keeps the note
			run.feed({Step::pad(x, kRow, true), Step::press(ButtonId::YEnc, true),
			          Step::turn(EncoderRole::Vertical, turn).then_wait(600), Step::press(ButtonId::YEnc, false),
			          Step::pad(x, kRow, false)});
		};

		repeat_turn(3, 1);
		repeat_turn(2, 1);
		repeat_turn(3, -1);

		// square 3 back to its one note, square 2's repeats kept
		expect(positions(row)).to_equal(std::vector<int32_t>{2 * square(), 2 * square() + square() / 2, 3 * square(),
		                                                     14 * square()});
	});

	it("records each call as a line on the recording fake", _ {
		RecordingNoteRowEdits edits;
		const project::NoteRowAddress row{.clip = project::ClipId{1}, .row = project::NoteRowId{2}};
		const project::PitchRow pitch{.clip = project::ClipId{1}, .pitch = 64};
		edits.made_rows[pitch] = row;

		(void)edits.change_length(row, -1, 0);
		(void)edits.rotate(pitch, 2);
		(void)edits.change_euclidean_events(row, 0);
		(void)edits.change_note_repeat(row, 1);
		expect(edits.create_row(pitch).value()).to_equal(std::optional{row});
		edits.mute_pad(row);
		edits.scroll_rows({.clip_id = 1}, -1);

		expect(edits.calls).to_equal(std::vector<std::string>{
		    "change_length 1.2 -1", "rotate 1:p64 +2", "change_euclidean_events 1.2 +0", "change_note_repeat 1.2 +1",
		    "create_row 1:p64", "mute_pad 1.2", "scroll_rows 1 -1"});
	});
});
// clang-format on

DELUGE_SPEC(note_row_edits_spec, note_row_edits_group)
