/// @file
/// @brief `bind::NoteWrites`: the host's port against the live instrument clip view. The placement writes are compared
///        with the same gesture through the view's own pads and encoders on a copy of the song (`ne::TwinRun`); the
///        held notes' semitone move and scroll ride, which the view's arms reach through the port, are asserted on
///        literal notes, rows and steps (their comparison with legacy is `clip_note_edits_differential_spec`'s).
///
/// The synth song's rows with notes are on pad rows 1 (squares 2, 3 and 14), 3 (squares 5 and 12) and 5 (square 9),
/// each note a square long at the clip's zoom; pad row 2 shows a pitch with no row.

#include "board_layout.hpp"
#include "gui/ui/note_edit_seam.h"
#include "gui/ui/shell_guest_note_session.h"
#include "gui/ui/shell_host/note_writes.h"
#include "model/model_stack.h"
#include "modulation/action/action_type.h"
#include "project/iterance.h"
#include "project/note_address.h"
#include "project/note_params.h"
#include "project/note_probability.h"
#include "project/topology/ids.h"
#include "ui/scenes/bind/ports/audition_voices.h"
#include "ui/scenes/bind/ports/error_code.h"
#include "ui/scenes/bind/ports/note_writes.h"
#include "ui/scenes/services/note_edit_session.h"

#include "definitions_cxx.hpp"
#include "gui/views/instrument_clip_root.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/instrument/instrument.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/song.h"
#include "modulation/automation/auto_param.h"

#include "support/note_edit_fakes.h"
#include "support/note_edit_rig.h"
#include "support/note_expression.h"
#include "support/scene_steps.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "ui/shell/profile.h"
#include "ui/widgets/core/input.h"

#include "board_layout.hpp"
#include "modulation/action/action_type.h"
#include "project/note_address.h"
#include "project/topology/ids.h"
#include <cstdint>

#include "cppspec.hpp"
#include "support/spec_main.h"
import deluge.base.containers.fixed_vector;

namespace bind = deluge::ui::scenes::bind;
namespace diff = deluge::ui::test::differential;
namespace ne = deluge::ui::test::note_edit;
using deluge::ui::test::note_expression::expression_at;
using deluge::ui::test::note_expression::kPressure;
using deluge::ui::test::note_expression::set_expression;
using deluge::ui::test::note_expression::stored;
namespace project = deluge::project;
using deluge::ui::scenes::spec::RecordingNoteWrites;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;
using diff::Step;

static_assert(bind::kMaxMovedNotes == deluge::ui::scenes::services::kMaxEditPresses,
              "a move answers as many notes as edit pads can be held");

namespace {

/// @brief The synth song's pad rows: one with notes at squares 2, 3 and 14, one with notes at 5 and 12, and one that
///        shows a pitch with no row.
constexpr uint8_t kRowA = 1;
constexpr uint8_t kRowB = 3;
constexpr uint8_t kEmptyPitch = 2;
/// @brief Longer than a tap, so a release keeps the note it pressed.
constexpr uint16_t kHeldMs = 1000;
/// @brief The audition column.
constexpr uint8_t kAudition = kDisplayWidth + 1;
/// @brief The velocity shortcut pad: the automation view's note editor, from an audition.
constexpr uint8_t kShortcutX = 15;
constexpr uint8_t kShortcutY = 1;
/// @brief A pad row of the note editor's velocity column: a velocity other than the default.
constexpr uint8_t kVelocityY = 5;

/// @brief The clip's square width in ticks.
uint32_t square() {
	return currentSong->persistentView.xZoom[NAVIGATION_CLIP];
}

/// @brief The clip zoomed to @p zoom ticks a square, as an undo puts a zoom back: the scene takes the song's.
void zoom_to(ne::TwinRun& run, uint32_t zoom) {
	currentSong->persistentView.xZoom[NAVIGATION_CLIP] = zoom;
	instrumentClipNavigationRestored();
	run.feed({Step::turn(ne::kIdle, 0)});
}

/// @brief The row on pad row @p y of the current clip, by its address.
project::NoteRowAddress address_at(uint8_t y) {
	InstrumentClip* clip = getCurrentInstrumentClip();
	const NoteRow* row = clip->getNoteRowOnScreen(y, currentSong);
	return row != nullptr ? deluge::bridge::address_of(*clip, *row).value_or(project::NoteRowAddress{})
	                      : project::NoteRowAddress{};
}

/// @brief The melodic pitch pad row @p y shows, as a row target with no row.
project::PitchRow pitch_at(uint8_t y) {
	InstrumentClip* clip = getCurrentInstrumentClip();
	return {.clip = project::ClipId{clip->id()},
	        .pitch = static_cast<int16_t>(clip->getYNoteFromYDisplay(y, currentSong))};
}

/// @brief The type of the newest undo step; -1 with none.
int32_t last_step_type() {
	const Action* last = actionLogger.firstAction[BEFORE];
	return last != nullptr ? static_cast<int32_t>(last->type) : -1;
}

/// @brief The current clip's row at @p pitch, by its address; an empty address with none.
project::NoteRowAddress row_of_pitch(int32_t pitch) {
	InstrumentClip* clip = getCurrentInstrumentClip();
	const NoteRow* row = clip->getNoteRowForYNote(pitch);
	return row != nullptr ? deluge::bridge::address_of(*clip, *row).value_or(project::NoteRowAddress{})
	                      : project::NoteRowAddress{};
}

/// @return The notes on the current clip's row at @p pitch, each `pos/length/velocity`; none without the row.
std::vector<std::string> notes_at(int32_t pitch) {
	std::vector<std::string> out;
	if (const NoteRow* row = getCurrentInstrumentClip()->getNoteRowForYNote(pitch)) {
		for (const Note& note : row->notes()) {
			out.push_back(std::format("{}/{}/{}", note.pos, note.length, note.velocity));
		}
	}
	return out;
}

/// @brief A note at @p pos on the current clip's row at @p pitch (made if none), outside any undo step.
void add_note_at(int32_t pitch, int32_t pos, int32_t length, int32_t velocity) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* clip = currentSong->setupModelStackWithCurrentClip(memory);
	ModelStackWithNoteRow* row = getCurrentInstrumentClip()->getOrCreateNoteRowForYNote(pitch, clip);
	(void)row->getNoteRow()->attemptNoteAdd(pos, length, velocity, project::kProbabilityValueCount, project::Iterance{},
	                                        std::to_underlying(project::FillMode::OFF), row);
}

/// @return The one held press.
deluge::gui::ui::note_edit::Press held_press() {
	for (uint8_t slot = 0; slot < deluge::gui::ui::note_edit::kSlots; slot++) {
		if (const std::optional<deluge::gui::ui::note_edit::Press> press = deluge::gui::ui::note_edit::at(slot)) {
			return *press;
		}
	}
	return {};
}

/// @brief The held notes moved @p offset semitones through the port.
std::optional<bind::MovedNotes> move_held_by_semitone(int8_t offset) {
	const auto held = deluge::gui::ui::note_edit::note_targets();
	return deluge::gui::shell_host::note_writes()
	    .move_by_semitone(std::span{held.begin(), held.end()}, offset)
	    .and_then([](const bind::SemitoneMove& move) { return move.moved; });
}

/// @brief The held notes riding a scroll of @p rows through the port.
std::optional<bind::MovedNotes> ride(int32_t rows) {
	const auto held = deluge::gui::ui::note_edit::note_targets();
	return deluge::gui::shell_host::note_writes().ride_scroll(std::span{held.begin(), held.end()},
	                                                          {.clip_id = getCurrentInstrumentClip()->id()}, rows);
}

/// @brief A tap on pad (@p x, @p y): its press, and its release held past a tap.
std::array<Step, 2> held_tap(uint8_t x, uint8_t y) {
	return {Step::pad(x, y, true).then_wait(kHeldMs), Step::pad(x, y, false)};
}

} // namespace

// clang-format off
describe note_writes_group("scenes::bind NoteWrites, the host's port over the instrument clip view's placement", $ {
	it("places a note at the instrument's default velocity as a press on an empty square does, in one NOTE_EDIT step", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin(held_tap(7, kRowB));
		const std::string legacy = ne::model_digest();

		run.begin();
		const int32_t steps = ne::undo_steps();
		const uint8_t velocity = getCurrentInstrument()->defaultVelocity;
		const std::expected<std::optional<bind::PlacedNote>, bind::ErrorCode> place =
		    deluge::gui::shell_host::note_writes().place(address_at(kRowB), 7 * square(), square());
		expect(place).to_have_value("no error");
		const std::optional<bind::PlacedNote> placed = place.value_or(std::nullopt);

		expect(placed.has_value()).to_be_true();
		if (placed.has_value()) {
			expect(placed->note).to_equal(project::NoteSpan{.row = address_at(kRowB), .pos = 7 * square()});
			expect(placed->velocity).to_equal(velocity);
		}
		expect(ne::undo_steps()).to_equal(steps + 1);
		expect(last_step_type()).to_equal(static_cast<int32_t>(ActionType::NOTE_EDIT));
		expect(ne::model_digest()).to_equal(legacy);
	});

	it("places a note at a given velocity as the note editor's add does, the velocity becoming the default", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		// the automation view's note editor through the velocity shortcut, then a pad on its velocity column
		run.begin({Step::pad(kAudition, kRowB, true), Step::pad(kShortcutX, kShortcutY, true),
		           Step::pad(kShortcutX, kShortcutY, false), Step::pad(kAudition, kRowB, false)});
		run.feed(held_tap(8, kVelocityY));
		const NoteRow* legacy_row = deluge::bridge::row_at(*currentSong, address_at(kRowB));
		Note* added = const_cast<NoteRow*>(legacy_row)->write_notes().try_get(
		    legacy_row->notes().first_at_or_after(static_cast<int32_t>(8 * square())));
		expect(added).not_().to_be_null();
		if (added == nullptr) {
			return;
		}
		const auto velocity = static_cast<uint8_t>(added->velocity);
		const std::string legacy = ne::clip_digest(*getCurrentInstrumentClip());
		const uint8_t legacy_default = getCurrentInstrument()->defaultVelocity;

		run.begin();
		const std::expected<std::optional<bind::PlacedNote>, bind::ErrorCode> place =
		    deluge::gui::shell_host::note_writes().place(address_at(kRowB), 8 * square(), square(), velocity);
		expect(place).to_have_value("no error");
		const std::optional<bind::PlacedNote> placed = place.value_or(std::nullopt);

		expect(placed.has_value()).to_be_true();
		if (placed.has_value()) {
			expect(placed->velocity).to_equal(velocity);
		}
		expect(getCurrentInstrument()->defaultVelocity).to_equal(legacy_default);
		expect(ne::clip_digest(*getCurrentInstrumentClip())).to_equal(legacy);
	});

	it("makes a pitch's row to place a note on it, as a press on an empty pitch does", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin(held_tap(4, kEmptyPitch));
		const std::string legacy = ne::model_digest();

		run.begin();
		const std::expected<std::optional<bind::PlacedNote>, bind::ErrorCode> place =
		    deluge::gui::shell_host::note_writes().place(pitch_at(kEmptyPitch), 4 * square(), square());
		expect(place).to_have_value("no error");
		const std::optional<bind::PlacedNote> placed = place.value_or(std::nullopt);

		expect(placed.has_value()).to_be_true();
		expect(ne::model_digest()).to_equal(legacy);
	});

	it("answers none for a place over a note or past the clip, changing nothing, a pitch's row and the default included", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		const std::string before = ne::model_digest();
		const uint8_t velocity = getCurrentInstrument()->defaultVelocity;

		const auto over = deluge::gui::shell_host::note_writes().place(address_at(kRowB), 5 * square(), square(), 33);
		expect(over).to_have_value("a refusal, not an error");
		expect(over.value_or(std::nullopt)).not_().to_have_value();
		const auto past = deluge::gui::shell_host::note_writes().place(
		    pitch_at(kEmptyPitch), static_cast<uint32_t>(getCurrentInstrumentClip()->loopLength()), square(), 33);
		expect(past).to_have_value("a refusal, not an error");
		expect(past.value_or(std::nullopt)).not_().to_have_value();
		expect(ne::model_digest()).to_equal(before);
		expect(getCurrentInstrument()->defaultVelocity).to_equal(velocity);
	});

	it("undoes a pitch's place as the press on the empty pitch undoes", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin(held_tap(4, kEmptyPitch));
		actionLogger.revert(BEFORE);
		const std::string legacy = ne::clip_digest(*getCurrentInstrumentClip());
		const auto legacy_rows = std::ssize(getCurrentInstrumentClip()->noteRows);

		run.begin();
		InstrumentClip* clip = getCurrentInstrumentClip();
		const auto rows = std::ssize(clip->noteRows);
		const project::PitchRow pitch = pitch_at(kEmptyPitch);
		expect(deluge::gui::shell_host::note_writes().place(pitch, 4 * square(), square()).has_value()).to_be_true();
		actionLogger.revert(BEFORE);

		// undoing the place removes the note and keeps the row, as legacy's press on the empty pitch does
		expect(std::ssize(clip->noteRows)).to_equal(rows + 1);
		const NoteRow* kept = clip->getNoteRowForYNote(pitch.pitch);
		expect(kept).not_().to_be_null();
		if (kept != nullptr) {
			expect(std::ssize(kept->notes())).to_equal(std::ptrdiff_t{0});
		}
		expect(legacy_rows).to_equal(rows + 1);
		expect(ne::clip_digest(*clip)).to_equal(legacy);
	});

	it("removes a blurred square's notes as a tap on it does", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		zoom_to(run, 2 * square());
		const std::string before = ne::model_digest();
		run.feed({Step::pad(1, kRowA, true), Step::pad(1, kRowA, false)});
		const std::string legacy = ne::model_digest();

		run.begin();
		zoom_to(run, 2 * square());
		expect(deluge::gui::shell_host::note_writes().remove(
		           {.row = address_at(kRowA), .pos = square(), .length = square()}))
		    .to_be_true();

		expect(legacy).not_().to_equal(before);
		expect(ne::model_digest()).to_equal(legacy);
	});

	it("shows of two blurred squares in one column the one whose first note starts first, the later press's here", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		const uint32_t z = square();
		{
			// row B gains notes at squares 1 and 3: at four times the zoom, square 0 holds them, first at 1; row A's
			// square 0 holds its notes at 2 and 3, first at 2
			alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
			ModelStackWithNoteRow* b = deluge::bridge::row_stack_at(memory, *currentSong, address_at(kRowB));
			for (const uint32_t x : {1u, 3u}) {
				(void)b->getNoteRow()->attemptNoteAdd(static_cast<int32_t>(x * z), static_cast<int32_t>(z), 64,
				                                      project::kProbabilityValueCount, project::Iterance{},
				                                      std::to_underlying(project::FillMode::OFF), b);
			}
		}
		zoom_to(run, 4 * z);

		run.feed({Step::pad(0, kRowA, true), Step::pad(0, kRowB, true)});

		const std::optional<project::NoteSpan> shown =
		    deluge::gui::ui::shared_note_edit_session().leftmost_target();
		expect(shown).to_equal(std::optional{project::NoteSpan{.row = address_at(kRowB), .pos = 0, .length = 4 * z}});
		run.feed({Step::pad(0, kRowB, false), Step::pad(0, kRowA, false)});
	});

	it("removes one note as a tap on it does, and answers false where there is none", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::pad(12, kRowB, true), Step::pad(12, kRowB, false)});
		const std::string legacy = ne::model_digest();

		run.begin();
		const project::NoteSpan note{.row = address_at(kRowB), .pos = 12 * square()};
		NoteRow* row = deluge::bridge::row_at(*currentSong, note.row);
		const auto notes = std::ssize(row->notes());

		expect(deluge::gui::shell_host::note_writes().remove(note)).to_be_true();
		expect(std::ssize(row->notes())).to_equal(notes - 1);
		expect(ne::model_digest()).to_equal(legacy);
		expect(deluge::gui::shell_host::note_writes().remove(note)).to_be_false();
	});

	it("sets a note's tail to an end, as a second press to its right does", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::pad(5, kRowB, true).then_wait(kHeldMs), Step::pad(8, kRowB, true),
		           Step::pad(8, kRowB, false), Step::pad(5, kRowB, false)});
		const std::string legacy = ne::model_digest();

		run.begin();
		const project::NoteSpan note{.row = address_at(kRowB), .pos = 5 * square()};
		expect(deluge::gui::shell_host::note_writes().set_tail(note, 9 * square())).to_be_true();

		NoteRow* row = deluge::bridge::row_at(*currentSong, note.row);
		Note* tailed = row->write_notes().try_get(row->notes().first_at_or_after(static_cast<int32_t>(note.pos)));
		expect(tailed->length).to_equal(static_cast<int32_t>(4 * square()));
		expect(ne::model_digest()).to_equal(legacy);
	});

	it("opens the tail press's NOTE_EDIT step when the length, clamped at the row's next note, stays as it was", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		// row B's note at square 5 runs up to its next note, at square 12, and the hold's step closes
		run.begin({Step::pad(5, kRowB, true).then_wait(kHeldMs), Step::pad(13, kRowB, true),
		           Step::pad(13, kRowB, false)});
		actionLogger.closeAction(ActionType::NOTE_EDIT);
		const std::string before = ne::clip_digest(*getCurrentInstrumentClip());
		const int32_t steps = ne::undo_steps();

		run.feed({Step::pad(13, kRowB, true), Step::pad(13, kRowB, false)});

		expect(notes_at(65)).to_equal(std::vector<std::string>{"120/168/80", "288/24/80"});
		expect(ne::clip_digest(*getCurrentInstrumentClip())).to_equal(before);
		expect(ne::undo_steps()).to_equal(steps + 1);
		expect(last_step_type()).to_equal(static_cast<int32_t>(ActionType::NOTE_EDIT));
		run.feed({Step::pad(5, kRowB, false)});
	});

	it("takes a held press's length to a tail press though its note left the press's place, as main's press keeps it", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::pad(5, kRowB, true).then_wait(kHeldMs)});
		actionLogger.closeAction(ActionType::NOTE_EDIT);
		// stands in for a ride that took the note off this row (walk 1 covers the real path)
		deluge::bridge::row_at(*currentSong, address_at(kRowB))->write_notes().delete_at_key(static_cast<int32_t>(5 * square()));
		const int32_t steps = ne::undo_steps();

		// square 8 is three squares on from the press; the square is taken in, the row's next note far enough off
		run.feed({Step::pad(8, kRowB, true), Step::pad(8, kRowB, false)});

		expect(held_press().length).to_equal(4 * square());
		expect(notes_at(65)).to_equal(std::vector<std::string>{"288/24/80"});
		expect(ne::undo_steps()).to_equal(steps + 1);
		expect(last_step_type()).to_equal(static_cast<int32_t>(ActionType::NOTE_EDIT));
		run.feed({Step::pad(5, kRowB, false)});
	});

	// No legacy gesture lengthens held notes by squares; the tail edit is the nearest.
	it("lengthens notes by squares", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		const project::NoteSpan note{.row = address_at(kRowB), .pos = 5 * square()};
		const std::array notes{note};

		expect(deluge::gui::shell_host::note_writes().change_lengths(notes, 2)).to_be_true();

		NoteRow* row = deluge::bridge::row_at(*currentSong, note.row);
		Note* lengthened = row->write_notes().try_get(row->notes().first_at_or_after(static_cast<int32_t>(note.pos)));
		expect(lengthened->length).to_equal(static_cast<int32_t>(3 * square()));
	});

	it("clears a shortening tail press's ticks on its row though the press's note left its place, as main does", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		// the press takes its note to the row's next note, at square 12: the press holds 168 ticks
		run.begin({Step::pad(5, kRowB, true).then_wait(kHeldMs), Step::pad(13, kRowB, true),
		           Step::pad(13, kRowB, false)});
		// stands in for a ride that took the note off this row (walk 1 covers the real path); another note lands in
		// the press's ticks
		deluge::bridge::row_at(*currentSong, address_at(kRowB))->write_notes().delete_at_key(static_cast<int32_t>(5 * square()));
		add_note_at(65, static_cast<int32_t>(8 * square()), static_cast<int32_t>(square()), 80);

		// square 7: the press shortens to 48 ticks, clearing [168, 288)
		run.feed({Step::pad(7, kRowB, true), Step::pad(7, kRowB, false)});

		expect(held_press().length).to_equal(2 * square());
		expect(notes_at(65)).to_equal(std::vector<std::string>{"288/24/80"});
		run.feed({Step::pad(5, kRowB, false)});
	});

	it("clears a shortening tail press's ticks though its note already has the new length, as main does", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::pad(5, kRowB, true).then_wait(kHeldMs), Step::pad(13, kRowB, true),
		           Step::pad(13, kRowB, false)});
		// the note cut to 48 ticks behind the press, which still holds 168; another note lands in the press's ticks
		NoteRow* row = deluge::bridge::row_at(*currentSong, address_at(kRowB));
		row->write_notes().try_get(row->notes().first_at_or_after(static_cast<int32_t>(5 * square())))
		    ->length = static_cast<int32_t>(2 * square());
		add_note_at(65, static_cast<int32_t>(8 * square()), static_cast<int32_t>(square()), 80);

		run.feed({Step::pad(7, kRowB, true), Step::pad(7, kRowB, false)});

		expect(held_press().length).to_equal(2 * square());
		expect(notes_at(65)).to_equal(std::vector<std::string>{"120/48/80", "288/24/80"});
		run.feed({Step::pad(5, kRowB, false)});
	});

	it("lengthens a held note by squares up to its row's next note, two turns in the hold's one step", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::pad(5, kRowB, true)});
		const int32_t steps = ne::undo_steps();
		const std::array notes{project::NoteSpan{.row = address_at(kRowB), .pos = 5 * square()}};

		expect(deluge::gui::shell_host::note_writes().change_lengths(notes, 2)).to_be_true();
		expect(notes_at(65)).to_equal(std::vector<std::string>{"120/72/80", "288/24/80"});
		expect(deluge::gui::shell_host::note_writes().change_lengths(notes, 10)).to_be_true();

		expect(notes_at(65)).to_equal(std::vector<std::string>{"120/168/80", "288/24/80"});
		expect(ne::undo_steps()).to_equal(steps);
		expect(last_step_type()).to_equal(static_cast<int32_t>(ActionType::NOTE_EDIT));
		run.feed({Step::pad(5, kRowB, false)});
	});

	it("nudges a note a tick as the held note's turn with the encoder pressed does", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::pad(5, kRowB, true), Step::press(ButtonId::XEnc, true),
		           Step::turn(EncoderRole::Horizontal, 1), Step::press(ButtonId::XEnc, false),
		           Step::pad(5, kRowB, false)});
		const std::string legacy = ne::model_digest();

		// the held pad's step, which the turn joins; a caller that turns held notes marks them turned
		run.begin({Step::pad(5, kRowB, true), Step::press(ButtonId::XEnc, true)});
		deluge::gui::ui::note_edit::mark_turned();
		const std::array notes{project::NoteSpan{.row = address_at(kRowB), .pos = 5 * square()}};
		expect(deluge::gui::shell_host::note_writes().nudge(notes, 1).value_or(false)).to_be_true();
		run.feed({Step::press(ButtonId::XEnc, false), Step::pad(5, kRowB, false)});

		expect(ne::model_digest()).to_equal(legacy);
	});

	it("carries the held pad with the nudged note, so a second nudge moves it again, as two turns do", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::pad(5, kRowB, true), Step::press(ButtonId::XEnc, true),
		           Step::turn(EncoderRole::Horizontal, 1), Step::turn(EncoderRole::Horizontal, 1)});
		const auto legacy_targets = deluge::gui::ui::note_edit::note_targets();
		run.feed({Step::press(ButtonId::XEnc, false), Step::pad(5, kRowB, false)});
		const std::string legacy = ne::model_digest();

		run.begin({Step::pad(5, kRowB, true), Step::press(ButtonId::XEnc, true)});
		for (int32_t turn = 0; turn < 2; ++turn) {
			const auto held = deluge::gui::ui::note_edit::note_targets();
			expect(deluge::gui::shell_host::note_writes().nudge(std::span{held.begin(), held.end()}, 1).value_or(false)).to_be_true();
		}
		const auto targets = deluge::gui::ui::note_edit::note_targets();
		expect(targets.size()).to_equal(size_t{1});
		if (targets.size() == 1 && legacy_targets.size() == 1) {
			expect(targets[0].pos).to_equal(5 * square() + 2);
			expect(targets[0]).to_equal(legacy_targets[0]);
		}
		run.feed({Step::press(ButtonId::XEnc, false), Step::pad(5, kRowB, false)});

		expect(ne::model_digest()).to_equal(legacy);
	});

	it("moves a held note a semitone up, its MPE with it, in the hold's NOTE_EDIT step, the press on its accidental", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::pad(5, kRowB, true)});
		set_expression(address_at(kRowB), kPressure, 5 * square(), square(), stored(300));
		const int32_t steps = ne::undo_steps();

		const std::optional<bind::MovedNotes> moved = move_held_by_semitone(1);

		expect(notes_at(65)).to_equal(std::vector<std::string>{"288/24/80"});
		expect(notes_at(66)).to_equal(std::vector<std::string>{"120/24/80"});
		expect(moved.has_value()).to_be_true();
		if (moved.has_value() && moved->size() == 1) {
			expect((*moved)[0]).to_equal(project::NoteSpan{.row = row_of_pitch(66), .pos = 120});
			expect(deluge::gui::ui::note_edit::note_targets()[0]).to_equal((*moved)[0]);
			expect(expression_at(row_of_pitch(66), kPressure, 120)).to_equal(stored(300));
		}
		expect(held_press().accidental_pitch).to_equal(std::optional<int16_t>{66});
		expect(ne::undo_steps()).to_equal(steps); // the press's open step, joined
		expect(last_step_type()).to_equal(static_cast<int32_t>(ActionType::NOTE_EDIT));

		actionLogger.revert(BEFORE);
		expect(notes_at(65)).to_equal(std::vector<std::string>{"120/24/80", "288/24/80"});
		expect(notes_at(66)).to_equal(std::vector<std::string>{});
		run.feed({Step::pad(5, kRowB, false)});
	});

	it("moves nothing when a held note's new row has a note over its start, or a press is on a blurred square", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		add_note_at(66, 108, 24, 33);
		run.feed({Step::pad(5, kRowB, true)});
		const std::string before = ne::model_digest();
		expect(move_held_by_semitone(1).has_value()).to_be_false();
		expect(ne::model_digest()).to_equal(before);
		run.feed({Step::pad(5, kRowB, false)});

		run.begin();
		zoom_to(run, 2 * square());
		run.feed({Step::pad(1, kRowA, true)});
		const std::string blurred = ne::model_digest();
		expect(move_held_by_semitone(1).has_value()).to_be_false();
		expect(ne::model_digest()).to_equal(blurred);
		run.feed({Step::pad(1, kRowA, false)});
	});

	it("takes the held notes in any order and answers in the order given", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::pad(5, kRowB, true), Step::pad(9, ne::kNoteRows[2], true)});
		const auto held = deluge::gui::ui::note_edit::note_targets();
		expect(held.size()).to_equal(size_t{2});
		if (held.size() != 2) {
			return;
		}
		const std::array reversed{held[1], held[0]};
		const std::optional<bind::SemitoneMove> move = deluge::gui::shell_host::note_writes().move_by_semitone(reversed, 1);
		const std::optional<bind::MovedNotes> moved = move.and_then([](const bind::SemitoneMove& m) { return m.moved; });
		expect(move).to_have_value();
		if (move.has_value()) {
			expect(move->error).not_().to_have_value();
			expect(move->shown.value_or(bind::NoteShown{}).note_code).to_equal(int16_t{70}, "the last held note named");
		}

		expect(moved.has_value()).to_be_true();
		if (moved.has_value() && moved->size() == 2) {
			expect((*moved)[0]).to_equal(project::NoteSpan{.row = row_of_pitch(70), .pos = 216});
			expect((*moved)[1]).to_equal(project::NoteSpan{.row = row_of_pitch(66), .pos = 120});
			const auto now = deluge::gui::ui::note_edit::note_targets();
			expect((*moved)[0]).to_equal(now[1]);
			expect((*moved)[1]).to_equal(now[0]);
		}
	});

	it("answers none for a move of notes no pad holds", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		const std::string before = ne::model_digest();
		const std::array notes{project::NoteSpan{.row = address_at(kRowB), .pos = 5 * square()}};

		expect(deluge::gui::shell_host::note_writes().move_by_semitone(notes, 1).has_value()).to_be_false();
		expect(ne::model_digest()).to_equal(before);
	});

	it("carries a held note onto the row a scroll brings under its pad, the scroll in the hold's step", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::pad(5, kRowB, true)});
		const int32_t scroll = getCurrentInstrumentClip()->yScroll;
		const int32_t steps = ne::undo_steps();

		const std::optional<bind::MovedNotes> moved = ride(1);

		expect(getCurrentInstrumentClip()->yScroll).to_equal(scroll + 1);
		expect(notes_at(65)).to_equal(std::vector<std::string>{"288/24/80"});
		expect(notes_at(67)).to_equal(std::vector<std::string>{"120/24/80"});
		expect(moved.has_value()).to_be_true();
		if (moved.has_value() && moved->size() == 1) {
			expect((*moved)[0]).to_equal(project::NoteSpan{.row = row_of_pitch(67), .pos = 120});
		}
		expect(ne::undo_steps()).to_equal(steps); // the press's open step, joined
		expect(last_step_type()).to_equal(static_cast<int32_t>(ActionType::NOTE_EDIT));
		run.feed({Step::pad(5, kRowB, false)});

		actionLogger.revert(BEFORE);
		expect(getCurrentInstrumentClip()->yScroll).to_equal(scroll);
		expect(notes_at(65)).to_equal(std::vector<std::string>{"120/24/80", "288/24/80"});
		expect(notes_at(67)).to_equal(std::vector<std::string>{});
	});

	it("lays a ridden note down at the length its press holds, though its note was cut short since", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::pad(5, kRowB, true)});
		deluge::bridge::row_at(*currentSong, address_at(kRowB))->write_notes()[0].length = 12;

		(void)ride(1);

		expect(notes_at(67)).to_equal(std::vector<std::string>{"120/24/80"});
		run.feed({Step::pad(5, kRowB, false)});
	});

	it("keeps a ridden note's press held with no note where its row is taken, landing it on a later ride's free row", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		add_note_at(67, 120, 24, 33);
		run.feed({Step::pad(5, kRowB, true)});

		(void)ride(1);
		expect(notes_at(65)).to_equal(std::vector<std::string>{"288/24/80"});
		expect(notes_at(67)).to_equal(std::vector<std::string>{"120/24/33"});
		expect(static_cast<int32_t>(deluge::gui::ui::note_edit::count())).to_equal(1);
		expect(held_press().delete_on_scroll).to_be_false();

		(void)ride(1);
		expect(notes_at(69)).to_equal(std::vector<std::string>{"120/24/80", "216/24/100"});
		expect(held_press().delete_on_scroll).to_be_true();
		run.feed({Step::pad(5, kRowB, false)});
	});

	it("puts a ridden note's MPE down with it on the later ride's free row, though its row was taken between", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		add_note_at(67, 120, 24, 33);
		run.feed({Step::pad(5, kRowB, true)});
		set_expression(address_at(kRowB), kPressure, 5 * square(), square(), stored(300));

		(void)ride(1);
		(void)ride(1);

		expect(notes_at(69)).to_equal(std::vector<std::string>{"120/24/80", "216/24/100"});
		expect(expression_at(row_of_pitch(69), kPressure, 120)).to_equal(stored(300));
		run.feed({Step::pad(5, kRowB, false)});
	});

	it("puts a ridden note's whole MPE down on a roomy row, though a close note on the row between cut it short", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		add_note_at(67, 132, 12, 33);
		run.feed({Step::pad(5, kRowB, true)});
		set_expression(address_at(kRowB), kPressure, 120, 12, stored(300));
		set_expression(address_at(kRowB), kPressure, 132, 12, stored(500));

		(void)ride(1);
		expect(notes_at(67)).to_equal(std::vector<std::string>{"120/12/80", "132/12/33"});
		(void)ride(1);

		expect(notes_at(69)).to_equal(std::vector<std::string>{"120/24/80", "216/24/100"});
		expect(expression_at(row_of_pitch(69), kPressure, 120)).to_equal(stored(300));
		expect(expression_at(row_of_pitch(69), kPressure, 132)).to_equal(stored(500));
		run.feed({Step::pad(5, kRowB, false)});
	});

	it("puts a held press's note back down on the ride's row when its note went from under it", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::pad(5, kRowB, true)});
		NoteRow* row = deluge::bridge::row_at(*currentSong, address_at(kRowB));
		row->write_notes().erase(row->write_notes().begin()); // the note at 120, outside any step

		(void)ride(1);

		expect(notes_at(67)).to_equal(std::vector<std::string>{"120/24/80"});
		expect(static_cast<int32_t>(deluge::gui::ui::note_edit::count())).to_equal(1);
		expect(held_press().delete_on_scroll).to_be_true();
		run.feed({Step::pad(5, kRowB, false)});
	});

	it("takes a kit note off and lets its press go when the scroll leaves its pad over no row", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin({Step::pad(9, ne::kKitRows[2], true)});
		InstrumentClip* clip = getCurrentInstrumentClip();
		const int32_t notes = static_cast<int32_t>(std::ssize(clip->noteRows[2].notes()));

		(void)ride(1);

		expect(static_cast<int32_t>(std::ssize(clip->noteRows[2].notes()))).to_equal(notes - 1);
		expect(static_cast<int32_t>(deluge::gui::ui::note_edit::count())).to_equal(0);
	});

	it("records each call as a line on the recording fake", _ {
		RecordingNoteWrites recording;
		bind::NoteWrites& writes = recording; // the port's own default velocity
		const project::NoteRowAddress row{.clip = project::ClipId{1}, .row = project::NoteRowId{2}};
		const project::NoteSpan note{.row = row, .pos = 48};
		const std::array notes{note};
		recording.placed = bind::PlacedNote{.note = note, .velocity = 90};

		expect(writes.place(row, 48, 24, 90)).to_equal(recording.placed);
		(void)writes.place(row, 96, 24);
		(void)writes.remove({.row = row, .pos = 0, .length = 48});
		(void)writes.set_tail(note, 72);
		(void)writes.change_lengths(notes, 1);
		(void)writes.nudge(notes, -1);
		(void)writes.move_by_semitone(notes, 1);
		(void)writes.ride_scroll(notes, {.clip_id = 1}, 2);

		expect(recording.calls).to_equal(std::vector<std::string>{
		    "place 1.2@48+24 v90", "place 1.2@96+24 v-", "remove 1.2@0+48", "set_tail 1.2@48 72",
		    "change_lengths 1.2@48 +1", "nudge 1.2@48 -1", "move_by_semitone 1.2@48 +1", "ride_scroll 1.2@48 1 +2"});
	});
});
// clang-format on

DELUGE_SPEC(note_writes_spec, note_writes_group)
