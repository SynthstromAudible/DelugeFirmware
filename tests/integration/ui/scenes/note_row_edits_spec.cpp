/// @file
/// @brief `bind::NoteRowEdits`: the host's port against the live instrument clip view, each edit compared with the
///        same edit made through the view's own pads and encoders on a copy of the song (`ne::TwinRun`).
///
/// The synth song's rows with notes are on pad rows 1, 3 and 5 (`ne::kNoteRows`); pad row 2 shows a pitch with no row.
/// The kit song's three drums are on pad rows 0 to 2.

#include "gui/ui/note_edit_seam.h"
#include "gui/ui/shell_host/shell_host.h"
#include "project/clip_address.h"
#include "project/iterance.h"
#include "project/note_params.h"
#include "project/note_probability.h"
#include "ui/scenes/bind/ports/note_edits.h"
#include "ui/scenes/bind/ports/note_row_edits.h"
#include "ui/scenes/bind/ports/note_writes.h"

#include "definitions_cxx.hpp"
#include "gui/views/instrument_clip_view.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/model_stack.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/song.h"
#include "music/accidental_display.h"
#include "music/spelling.h"

#include "support/differential/differential.h"
#include "support/note_edit_fakes.h"
#include "support/note_edit_rig.h"

#include "cppspec.hpp"

#include <algorithm>
#include <initializer_list>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "support/spec_main.h"

namespace diff = deluge::ui::test::differential;
namespace ne = deluge::ui::test::note_edit;
namespace project = deluge::project;
using deluge::ui::scenes::spec::RecordingNoteRowEdits;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;
using diff::Step;

namespace {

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
		                                         project::Iterance{}, std::to_underlying(project::FillMode::OFF), made,
		                                         nullptr);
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
	const deluge::music::SpelledKey key{currentSong->project.scale.key};
	for (int32_t y = 0; y < kDisplayHeight; ++y) {
		const int32_t shown = clip->getYNoteFromYDisplay(y, currentSong);
		const std::optional<deluge::music::PitchRange> hidden = deluge::music::hidden_pitches(key, shown);
		if (shown == pitch || (hidden.has_value() && hidden->first <= pitch && pitch <= hidden->last)) {
			return y;
		}
	}
	return std::nullopt;
}

} // namespace

// clang-format off
describe note_row_edits_group("scenes::bind NoteRowEdits, the host's port over the instrument clip view's row edits", $ {
	it("shortens the auditioned row by a square as the view's horizontal turn does", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::pad(kAudition, kRow, true)});
		const std::string before = ne::model_digest();
		run.feed({Step::turn(EncoderRole::Horizontal, -1), Step::turn(EncoderRole::Horizontal, -1)});
		const std::string legacy = ne::model_digest();

		run.begin({Step::pad(kAudition, kRow, true)});
		deluge::gui::shell_host::note_row_edits().change_length(selected(), -1);
		deluge::gui::shell_host::note_row_edits().change_length(selected(), -1);

		expect(legacy).not_().to_equal(before);
		expect(ne::model_digest()).to_equal(legacy);
	});

	it("makes a pitch's row to change its length", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::pad(kAudition, kEmptyPitch, true)});
		const std::string before = ne::model_digest();
		run.feed({Step::turn(EncoderRole::Horizontal, -1), Step::turn(EncoderRole::Horizontal, -1)});
		const std::string legacy = ne::model_digest();

		run.begin({Step::pad(kAudition, kEmptyPitch, true)});
		expect(std::holds_alternative<project::PitchRow>(selected())).to_be_true();
		deluge::gui::shell_host::note_row_edits().change_length(selected(), -1);
		deluge::gui::shell_host::note_row_edits().change_length(selected(), -1);

		expect(legacy).not_().to_equal(before);
		expect(ne::model_digest()).to_equal(legacy);
	});

	it("rotates the auditioned row's notes a square as the view's turn with the encoder pressed does", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::pad(kAudition, kRow, true), Step::press(ButtonId::XEnc, true)});
		(void)run.popups();
		const std::string before = ne::model_digest();
		run.feed({Step::turn(EncoderRole::Horizontal, 1)});
		const std::string legacy = ne::model_digest();
		const std::vector<std::string> legacy_popups = run.popups();

		run.begin({Step::pad(kAudition, kRow, true), Step::press(ButtonId::XEnc, true)});
		(void)run.popups();
		deluge::gui::shell_host::note_row_edits().rotate(selected(), 1);

		expect(legacy).not_().to_equal(before);
		expect(ne::model_digest()).to_equal(legacy);
		expect(run.popups()).to_equal(legacy_popups);
	});

	it("changes the auditioned row's Euclidean events as the view's vertical turn with the encoder pressed does", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::pad(kAudition, kRow, true), Step::press(ButtonId::YEnc, true)});
		const std::string before = ne::model_digest();
		run.feed({Step::turn(EncoderRole::Vertical, 3)});
		const std::string legacy = ne::model_digest();

		run.begin({Step::pad(kAudition, kRow, true), Step::press(ButtonId::YEnc, true)});
		deluge::gui::shell_host::note_row_edits().change_euclidean_events(selected(), 3);

		expect(legacy).not_().to_equal(before);
		expect(ne::model_digest()).to_equal(legacy);
	});

	it("shows the auditioned row's Euclidean count for no change, as the encoder's press does", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::pad(kAudition, kRow, true)});
		(void)run.popups();
		const std::string before = ne::model_digest();
		run.feed({Step::press(ButtonId::YEnc, true)});
		const std::vector<std::string> legacy_popups = run.popups();

		run.begin({Step::pad(kAudition, kRow, true)});
		(void)run.popups();
		deluge::gui::shell_host::note_row_edits().change_euclidean_events(selected(), 0);

		expect(ne::model_digest()).to_equal(before);
		expect(legacy_popups.empty()).to_be_false();
		expect(run.popups()).to_equal(legacy_popups);
	});

	it("shows the held note's repeat count for no change, as the encoder's press does", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::pad(2, kRow, true)});
		(void)run.popups();
		const std::string before = ne::model_digest();
		run.feed({Step::press(ButtonId::YEnc, true)});
		const std::vector<std::string> legacy_popups = run.popups();

		run.begin({Step::pad(2, kRow, true)});
		(void)run.popups();
		deluge::gui::shell_host::note_row_edits().change_note_repeat(address_at(kRow), 0);

		expect(ne::model_digest()).to_equal(before);
		expect(legacy_popups).to_equal(std::vector<std::string>{"popup: Note repeats: 1"});
		expect(run.popups()).to_equal(legacy_popups);
	});

	it("changes the held note's repeats as the view's vertical turn with the encoder pressed does", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::pad(2, kRow, true), Step::press(ButtonId::YEnc, true)});
		const std::string before = ne::model_digest();
		run.feed({Step::turn(EncoderRole::Vertical, 1)});
		const std::string legacy = ne::model_digest();

		run.begin({Step::pad(2, kRow, true), Step::press(ButtonId::YEnc, true)});
		deluge::gui::shell_host::note_row_edits().change_note_repeat(address_at(kRow), 1);

		expect(legacy).not_().to_equal(before);
		expect(ne::model_digest()).to_equal(legacy);
	});

	it("leaves a note held on another row alone", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::pad(2, kRow, true), Step::press(ButtonId::YEnc, true)});
		const std::string before = ne::model_digest();

		deluge::gui::shell_host::note_row_edits().change_note_repeat(address_at(3), 1);

		expect(ne::model_digest()).to_equal(before);
	});

	it("makes a melodic pitch's row, as the note editor's empty pitch makes it, and answers its address", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		InstrumentClip* clip = getCurrentInstrumentClip();
		const auto pitch = static_cast<int16_t>(clip->getYNoteFromYDisplay(kEmptyPitch, currentSong));
		const auto rows = std::ssize(clip->noteRows);
		{
			alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
			(void)instrumentClipView.createNoteRowForYDisplay(currentSong->setupModelStackWithCurrentClip(memory),
			                                                  kEmptyPitch);
		}
		const std::string legacy = ne::model_digest();

		run.begin();
		clip = getCurrentInstrumentClip();
		const std::optional<project::NoteRowAddress> made = deluge::gui::shell_host::note_row_edits().create_row(
		    {.clip = project::ClipId{clip->id()}, .pitch = pitch});

		expect(made.has_value()).to_be_true();
		expect(std::ssize(clip->noteRows)).to_equal(rows + 1);
		if (made.has_value()) {
			const NoteRow* row = deluge::bridge::row_at(*currentSong, *made);
			expect(row).not_().to_be_null();
			if (row != nullptr) {
				expect(static_cast<int32_t>(row->y())).to_equal(static_cast<int32_t>(pitch));
			}
		}
		expect(ne::model_digest()).to_equal(legacy);
	});

	it("refuses a row for a pitch of another clip", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		InstrumentClip* clip = getCurrentInstrumentClip();
		const std::string before = ne::model_digest();

		expect(deluge::gui::shell_host::note_row_edits()
		           .create_row({.clip = project::ClipId{clip->id() + 1000}, .pitch = 64})
		           .has_value())
		    .to_be_false();
		expect(ne::model_digest()).to_equal(before);
	});

	it("toggles a row's mute as its mute pad does", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		const std::string before = ne::model_digest();
		run.feed({Step::pad(kMute, kRow, true), Step::pad(kMute, kRow, false)});
		const std::string legacy = ne::model_digest();

		run.begin();
		deluge::gui::shell_host::note_row_edits().mute_pad(address_at(kRow));

		expect(legacy).not_().to_equal(before);
		expect(ne::model_digest()).to_equal(legacy);
	});

	it("deselects a kit's drum for a pad row with no row, as its mute pad does", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin({Step::pad(kAudition, 1, true), Step::pad(kAudition, 1, false)});
		const std::string selected_before = ne::ui_digest();
		run.feed({Step::pad(kMute, 5, true), Step::pad(kMute, 5, false)});
		const std::string legacy = ne::ui_digest();

		run.begin({Step::pad(kAudition, 1, true), Step::pad(kAudition, 1, false)});
		deluge::gui::shell_host::note_row_edits().mute_pad(instrumentClipView.row_address_at(5));

		expect(legacy).not_().to_equal(selected_before);
		expect(ne::ui_digest()).to_equal(legacy);
	});

	it("scrolls the clip's rows as the view's vertical turn does", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		const std::string before = ne::model_digest();
		run.feed({Step::turn(EncoderRole::Vertical, 1)});
		const std::string legacy = ne::model_digest() + " | " + ne::ui_digest();

		run.begin();
		deluge::gui::shell_host::note_row_edits().scroll_rows(current_clip(), 1);

		expect(legacy).not_().to_equal(before);
		expect(ne::model_digest() + " | " + ne::ui_digest()).to_equal(legacy);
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

		deluge::gui::shell_host::note_row_edits().rotate(off, 1);
		deluge::gui::shell_host::note_row_edits().mute_pad(off);
		deluge::gui::shell_host::note_row_edits().change_euclidean_events(off, 0);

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

		deluge::gui::shell_host::note_row_edits().rotate(accidental, 1);
		deluge::gui::shell_host::note_row_edits().mute_pad(accidental);
		deluge::gui::shell_host::note_row_edits().change_euclidean_events(accidental, 0);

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
			deluge::gui::shell_host::note_edits().change_row(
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
		MusicalKey& key = currentSong->project.scale.key;
		const int16_t root = key.rootNote;
		for (const bool flats : {false, true}) {
			// the first root, from the song's, in the spelling wanted
			for (int16_t r = root; r < root + 12; ++r) {
				key.rootNote = r;
				if (deluge::music::prefers_flats(key) == flats) {
					break;
				}
			}
			expect(deluge::music::prefers_flats(key)).to_equal(flats);
			const uint8_t y = row_below_a_gap();
			const auto accidental = static_cast<int16_t>(clip->getYNoteFromYDisplay(y, currentSong) + 1);
			const project::PitchRow pitch{.clip = project::ClipId{clip->id()}, .pitch = accidental};
			const std::optional<int32_t> expected = drawn_on(accidental);
			expect(expected).to_equal(std::optional<int32_t>{flats ? y + 1 : y});

			expect(instrumentClipView.row_display_y(pitch)).to_equal(expected);
			const project::NoteRowAddress own = add_row(accidental, {8});
			expect(instrumentClipView.row_display_y(own)).to_equal(expected);
		}
		key.rootNote = root;
	});

	// A run of turns that comes back to where it began keeps its step, whose undo changes nothing: BACK then undoes
	// that step, not the edit made before it.
	it("keeps the length step of a run that returns to its start, the row as it was", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		const std::string before = ne::clip_digest(*getCurrentInstrumentClip());

		run.feed({Step::pad(kAudition, kRow, true), Step::turn(EncoderRole::Horizontal, 1),
		          Step::turn(EncoderRole::Horizontal, -1), Step::pad(kAudition, kRow, false)});

		expect(ne::undo_steps()).to_equal(1);
		expect(newest_step_type()).to_equal(std::optional{static_cast<int32_t>(ActionType::NOTEROW_LENGTH_EDIT)});
		expect(ne::clip_digest(*getCurrentInstrumentClip())).to_equal(before);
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

	it("records each call as a line on the recording fake", _ {
		RecordingNoteRowEdits edits;
		const project::NoteRowAddress row{.clip = project::ClipId{1}, .row = project::NoteRowId{2}};
		const project::PitchRow pitch{.clip = project::ClipId{1}, .pitch = 64};
		edits.made_rows[pitch] = row;

		edits.change_length(row, -1);
		edits.rotate(pitch, 2);
		edits.change_euclidean_events(row, 0);
		edits.change_note_repeat(row, 1);
		expect(edits.create_row(pitch)).to_equal(std::optional{row});
		edits.mute_pad(row);
		edits.scroll_rows({.clip_id = 1}, -1);

		expect(edits.calls).to_equal(std::vector<std::string>{
		    "change_length 1.2 -1", "rotate 1:p64 +2", "change_euclidean_events 1.2 +0", "change_note_repeat 1.2 +1",
		    "create_row 1:p64", "mute_pad 1.2", "scroll_rows 1 -1"});
	});
});
// clang-format on

DELUGE_SPEC(note_row_edits_spec, note_row_edits_group)
