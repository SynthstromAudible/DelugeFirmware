/// @file
/// @brief `bind::NoteEdits`: the host's port against the real `instrumentClipView` and a real `Song`/clip, and the
///        menu's note leaves over a recording port.
///
/// **Reads** resolve a span or a row by its address: a note's own velocity, a square's mean over its notes, a row's
/// params; a melodic pitch with no row answers nothing and makes no row.
///
/// **Writes** run the instrument clip view's engines, which keep legacy's gate: a note or row edit commits only with
/// its popup up or its editor open. The examples that write open the editor over the clip view, as production does,
/// which is also what makes `ActionLogger::getNewAction`'s current-UI gate (`model/action/action_logger.cpp`) a real
/// question rather than one an empty UI stack answers for free. One example pins the gate's other side.
///
/// **The kit example** pins the clip's `yScroll` to 0: `InstrumentClip::getNoteRowOnScreen`'s kit arm indexes
/// `noteRows` at `yDisplay + yScroll`, and the constructor derives a non-zero `yScroll` from the song's root note
/// (`InstrumentClip::InstrumentClip` in `instrument_clip.cpp`), so with it at 0 pad row 0 is `noteRows[0]`, where
/// `add_drum`'s one drum row goes.

#include "gui/ui/note_edit_seam.h"
#include "gui/ui/shell_guest_note_session.h"
#include "gui/ui/shell_host/audition_voices.h"
#include "gui/ui/shell_host/note_edits.h"
#include "gui/ui/shell_host/note_row_edits.h"
#include "model/consequence/consequence.h"
#include "modulation/action/action_type.h"
#include "project/iterance.h"
#include "project/note_address.h"
#include "project/note_params.h"
#include "project/note_probability.h"
#include "project/sequence_direction.h"
#include "project/topology/ids.h"
#include "ui/scenes/bind/ports/note_edits.h"
#include "ui/scenes/menu/bindings.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/nodes/note.h"
#include "ui/scenes/services/note_edit_session.h"
#include "ui/scenes/services/note_readout.h"

#include "definitions_cxx.hpp"
#include "gui/views/instrument_clip_root.h"
#include "hid/display/display.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/consequence/consequence_edit.h"
#include "model/drum/gate_drum.h"
#include "model/edits/reversible_edit.h"
#include "model/instrument/instrument.h"
#include "model/model_stack.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/song.h"
#include "processing/engines/audio_engine.h"

#include "support/global_guest_menu.h"
#include "support/host_note_turns.h"
#include "support/note_edit_fakes.h"
#include "support/note_edit_rig.h"
#include "support/popup_capture.h"
#include "support/root_input.h"
#include "support/song_fixture.h"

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

#include "modulation/action/action_type.h"
#include "project/note_address.h"
#include "project/topology/ids.h"
#include "ui/scenes/bind/ports/ports.h"
#include <cstdint>
#include <span>
#include <variant>

#include "support/test_paths.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace menu = deluge::ui::scenes::menu;
namespace nodes = deluge::ui::scenes::menu::nodes;
namespace project = deluge::project;
using deluge::ui::scenes::services::EditPress;
using deluge::ui::scenes::services::NoteEditSession;
using deluge::ui::scenes::spec::open_note_mode_over_clip_view;
using deluge::ui::scenes::spec::RecordingNoteEdits;
using deluge::ui::test::note_edit::RealNoteSelectionGuard;
namespace root_input = deluge::ui::test::root_input;
using deluge::ui::test::note_edit::undo_steps;

namespace {

/// @brief The shell's note-edit session is real UI state a spec borrows and must give back.
struct RestoreNoteEditSession {
	NoteEditSession saved = deluge::gui::ui::shared_note_edit_session();
	~RestoreNoteEditSession() { deluge::gui::ui::shared_note_edit_session() = saved; }
};

/// @brief Close the undo action an example's committed edit opened, however it ends.
///
/// `actionLogger` is a process singleton, and `ActionAddition::ALLOWED` lets a later example's edit
/// join a still-open action whose clip belongs to this example's song. `closeAction` is legacy's own
/// way to end one. **Not `deleteAllLogs()`**: it frees every action in both logs, every earlier example's included,
/// where `closeAction` frees nothing.
struct ActionLogGuard {
	ActionLogGuard(const ActionLogGuard&) = delete;
	ActionLogGuard& operator=(const ActionLogGuard&) = delete;
	ActionLogGuard() = default;
	~ActionLogGuard() { actionLogger.closeAction(ActionType::NOTE_EDIT); }
};

/// @brief The clip's square width in ticks.
uint32_t square() {
	return currentSong->persistentView.xZoom[NAVIGATION_CLIP];
}

/// @brief A row made at pad row @p y of the current synth clip, with a square-long note at each square in @p squares at
///        the velocity beside it.
/// @return The row's address.
project::NoteRowAddress row_with_notes(uint8_t y, std::initializer_list<std::pair<uint32_t, int32_t>> squares) {
	InstrumentClip* const clip = getCurrentInstrumentClip();
	const std::optional<project::NoteRowAddress> made = deluge::gui::shell_host::create_note_row(
	    {.clip = project::ClipId{clip->id()},
		 .pitch = static_cast<int16_t>(clip->getYNoteFromYDisplay(y, currentSong))});
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithNoteRow* row = made ? deluge::bridge::row_stack_at(memory, *currentSong, *made) : nullptr;
	if (row == nullptr) {
		return {};
	}
	for (const auto& [x, velocity] : squares) {
		(void)row->getNoteRow()->attemptNoteAdd(static_cast<int32_t>(x * square()), static_cast<int32_t>(square()),
		                                        velocity, project::kProbabilityValueCount, project::Iterance{},
		                                        std::to_underlying(project::FillMode::OFF), row);
	}
	return made.value_or(project::NoteRowAddress{});
}

/// @brief The note on @p row at square @p x.
Note* note_at(project::NoteRowAddress row, uint32_t x) {
	NoteRow* found = deluge::bridge::row_at(*currentSong, row);
	return found != nullptr
	           ? found->write_notes().try_get(found->notes().first_at_or_after(static_cast<int32_t>(x * square())))
			   : nullptr;
}

/// @brief The melodic pitch pad row @p y of the current clip shows, as a row target with no row.
project::PitchRow pitch_at(uint8_t y) {
	InstrumentClip* clip = getCurrentInstrumentClip();
	return {.clip = project::ClipId{clip->id()},
	        .pitch = static_cast<int16_t>(clip->getYNoteFromYDisplay(y, currentSong))};
}

/// @brief The records of the newest undo step: how many, and the merge key of each that is an Edit's.
struct StepRecords {
	int32_t count = 0;
	std::vector<std::optional<deluge::edits::MergeKey>> keys;
};
StepRecords newest_step_records() {
	StepRecords records;
	const Action* step = actionLogger.firstAction[BEFORE];
	for (const Consequence* c = step != nullptr ? step->firstConsequence : nullptr; c != nullptr; c = c->next) {
		records.count++;
		if (c->type == Consequence::CONSEQUENCE_EDIT) {
			records.keys.push_back(static_cast<const ConsequenceEdit*>(c)->merge_key());
		}
	}
	return records;
}

} // namespace

// clang-format off
describe note_edits_group("scenes::bind NoteEdits, the host's port over the instrument clip view's engines", $ {
	it("reads a note's velocity, and a blurred square's mean velocity over its notes", _ {
		RestoreNoteEditSession restore;
		RealNoteSelectionGuard guard; // the `display` and `currentPlaybackMode` seeds; no note is pressed
		auto f = deluge::ui::scenes::spec::make_synth_song();
		const project::NoteRowAddress one = row_with_notes(0, {{0, 90}});
		const project::NoteRowAddress two = row_with_notes(1, {{0, 80}, {1, 100}});
		deluge::ui::scenes::bind::NoteEdits& edits = deluge::gui::shell_host::note_edits();

		expect(edits.velocity({.row = one, .pos = 0, .length = 0})).to_equal(std::optional<uint8_t>{90});
		expect(edits.velocity({.row = two, .pos = 0, .length = 2 * square()})).to_equal(std::optional<uint8_t>{90});
		expect(edits.velocity({.row = one, .pos = square(), .length = 0}).has_value()).to_be_false();
	});

	it("changes both notes of a blurred square's velocity through the note editor's root, as one NOTE_EDIT action", _ {
		deluge::ui::scenes::spec::UiStackGuard ui_guard;
		deluge::ui::scenes::spec::GlobalGuestGuard guest_guard;
		ActionLogGuard logs;
		RestoreNoteEditSession restore;
		RealNoteSelectionGuard guard;
		auto f = deluge::ui::scenes::spec::make_synth_song();
		const project::NoteRowAddress two = row_with_notes(1, {{0, 80}, {1, 100}});
		expect(open_note_mode_over_clip_view(f, menu::MenuContext::Root::NoteEditor)).to_be_true();
		const int32_t steps = undo_steps();
		const std::array spans{project::NoteSpan{.row = two, .pos = 0, .length = 2 * square()}};

		deluge::ui::scenes::spec::turn_notes(spans, {.param = project::NoteParam::VELOCITY, .offset = 1});

		expect(note_at(two, 0)->velocity).to_equal(81);
		expect(note_at(two, 1)->velocity).to_equal(101);
		expect(undo_steps()).to_equal(steps + 1);
		const Action* filed = actionLogger.firstAction[BEFORE];
		expect(filed).not_().to_be_null();
		if (filed != nullptr) {
			expect(static_cast<int32_t>(filed->type)).to_equal(static_cast<int32_t>(ActionType::NOTE_EDIT));
		}
		expect(display->hasPopup()).to_be_false(); // the editor shows the value; no popup covers it
	});

	it("writes an iterance outright", _ {
		deluge::ui::scenes::spec::UiStackGuard ui_guard;
		deluge::ui::scenes::spec::GlobalGuestGuard guest_guard;
		ActionLogGuard logs;
		RestoreNoteEditSession restore;
		RealNoteSelectionGuard guard;
		auto f = deluge::ui::scenes::spec::make_synth_song();
		const project::NoteRowAddress one = row_with_notes(0, {{0, 90}});
		expect(open_note_mode_over_clip_view(f, menu::MenuContext::Root::NoteEditor)).to_be_true();
		const std::array spans{project::NoteSpan{.row = one, .pos = 0, .length = 0}};

		deluge::ui::scenes::spec::turn_notes(
		    spans, {.param = project::NoteParam::ITERANCE, .iterance = project::Iterance{2, 0b01}});

		expect(note_at(one, 0)->iterance.packed()).to_equal(project::Iterance{2, 0b01}.packed());
	});

	it("changes nothing on a first turn with no popup and no editor open, and raises the popup", _ {
		RestoreNoteEditSession restore;
		RealNoteSelectionGuard guard;
		auto f = deluge::ui::scenes::spec::make_synth_song();
		root_input::open();
		guard.select_note(80);
		root_input::tick();
		const std::optional<project::NoteSpan> target = deluge::gui::ui::shared_note_edit_session().leftmost_target();
		expect(target.has_value()).to_be_true();
		expect(display->hasPopup()).to_be_false();
		deluge::gui::ui::note_edit::take(deluge::gui::ui::note_edit::Surface::CLIP_GRID); // the grid takes the turn
		const int32_t steps = undo_steps();
		deluge::ui::scenes::spec::PopupCapture popups;

		deluge::ui::scenes::spec::turn_notes(deluge::gui::ui::note_edit::note_targets(),
		                                                   {.param = project::NoteParam::VELOCITY, .offset = 1});

		expect(deluge::gui::shell_host::note_edits().velocity(*target)).to_equal(std::optional<uint8_t>{80});
		deluge::gui::ui::note_edit::give_up(deluge::gui::ui::note_edit::Surface::CLIP_GRID);
		expect(popups.last_popup()).to_equal(std::string{"Velocity: 80"});
		expect(undo_steps()).to_equal(steps);
	});

	// A held press whose note an undo took away keeps the values it was pressed with: a turn shows those, and with
	// its popup up steps them, as main's.
	it("turns a held press's own values when its note is gone", _ {
		deluge::ui::scenes::spec::UiStackGuard ui_guard;
		ActionLogGuard logs;
		RestoreNoteEditSession restore;
		RealNoteSelectionGuard guard;
		auto f = deluge::ui::scenes::spec::make_synth_song();
		root_input::open();
		guard.select_note(80);
		root_input::tick();
		NoteRow* row = f.clip->getNoteRowOnScreen(0, currentSong);
		expect(row).not_().to_be_null();
		if (row == nullptr) {
			return;
		}
		row->write_notes().erase(row->write_notes().begin(), row->write_notes().end());
		root_input::open(); // the clip view takes the turns, as when it is the current UI
		actionLogger.closeAction(ActionType::NOTE_EDIT); // the press's own step is done: a turn opens one of its own
		const int32_t steps = undo_steps();
		deluge::ui::scenes::spec::PopupCapture popups;
		deluge::ui::scenes::bind::NoteEdits& edits = deluge::gui::shell_host::note_edits();

		deluge::ui::scenes::spec::turn_notes(deluge::gui::ui::note_edit::note_targets(),
		                   {.param = project::NoteParam::ITERANCE, .offset = 1, .through_custom = false});
		expect(popups.last_popup()).to_equal(std::string{"Iterance: OFF"});

		deluge::ui::scenes::spec::turn_notes(deluge::gui::ui::note_edit::note_targets(),
		                   {.param = project::NoteParam::PROBABILITY, .offset = -1, .through_custom = false});
		expect(popups.last_popup()).to_equal(std::string{"Probability 95%"});
		const std::optional<uint8_t> slot = deluge::gui::ui::note_edit::leftmost();
		const std::optional<deluge::gui::ui::note_edit::Press> press =
		    slot.has_value() ? deluge::gui::ui::note_edit::at(*slot) : std::nullopt;
		expect(press.has_value()).to_be_true();
		if (press.has_value()) {
			expect(static_cast<int32_t>(press->probability)).to_equal(19);
		}
		expect(row->notes().empty()).to_be_true();
		// the step a turn with its popup up opens, empty as no note changed
		expect(undo_steps()).to_equal(steps + 1);
		const Action* filed = actionLogger.firstAction[BEFORE];
		expect(filed).not_().to_be_null();
		if (filed != nullptr) {
			expect(static_cast<int32_t>(filed->type)).to_equal(static_cast<int32_t>(ActionType::NOTE_EDIT));
			expect(filed->firstConsequence).to_be_null();
		}
	});

	it("turns a note's velocity with a popup up as one NOTE_EDIT step of one record, a further detent joining it", _ {
		deluge::ui::scenes::spec::UiStackGuard ui_guard;
		ActionLogGuard logs;
		RestoreNoteEditSession restore;
		RealNoteSelectionGuard guard;
		auto f = deluge::ui::scenes::spec::make_synth_song();
		const project::NoteRowAddress one = row_with_notes(0, {{0, 90}});
		root_input::open();
		deluge::ui::scenes::spec::PopupCapture popups;
		deluge::gui::ui::shared_note_edit_session().readout().show("Velocity: 90", deluge::ui::scenes::services::ReadoutKind::General);
		const int32_t steps = undo_steps();
		const std::array spans{project::NoteSpan{.row = one, .pos = 0, .length = 0}};
		deluge::ui::scenes::bind::NoteEdits& edits = deluge::gui::shell_host::note_edits();

		deluge::ui::scenes::spec::turn_notes(spans, {.param = project::NoteParam::VELOCITY, .offset = 1});
		expect(note_at(one, 0)->velocity).to_equal(91);
		expect(popups.last_popup()).to_equal(std::string{"Velocity: 91"});
		expect(undo_steps()).to_equal(steps + 1);
		deluge::ui::scenes::spec::turn_notes(spans, {.param = project::NoteParam::VELOCITY, .offset = 1});

		expect(note_at(one, 0)->velocity).to_equal(92);
		expect(popups.last_popup()).to_equal(std::string{"Velocity: 92"});
		expect(undo_steps()).to_equal(steps + 1);
		const StepRecords records = newest_step_records();
		expect(records.count).to_equal(1);
		expect(records.keys).to_equal(std::vector{std::optional{deluge::edits::MergeKey::RECORD_PAIRS}});
		expect(static_cast<int32_t>(getCurrentInstrument()->defaultVelocity)).to_equal(92);
	});

	it("shows which way notes of different velocities went, not a value", _ {
		deluge::ui::scenes::spec::UiStackGuard ui_guard;
		ActionLogGuard logs;
		RestoreNoteEditSession restore;
		RealNoteSelectionGuard guard;
		auto f = deluge::ui::scenes::spec::make_synth_song();
		const project::NoteRowAddress low = row_with_notes(0, {{0, 80}});
		const project::NoteRowAddress high = row_with_notes(1, {{0, 100}});
		root_input::open();
		deluge::ui::scenes::spec::PopupCapture popups;
		deluge::gui::ui::shared_note_edit_session().readout().show("Velocity: 80", deluge::ui::scenes::services::ReadoutKind::General);
		const std::array spans{project::NoteSpan{.row = low, .pos = 0, .length = 0},
		                       project::NoteSpan{.row = high, .pos = 0, .length = 0}};

		deluge::ui::scenes::spec::turn_notes(spans, {.param = project::NoteParam::VELOCITY, .offset = 1});
		expect(popups.last_popup()).to_equal(std::string{"Velocity increased"});
		deluge::ui::scenes::spec::turn_notes(spans,
		                                                   {.param = project::NoteParam::VELOCITY, .offset = -1});
		expect(popups.last_popup()).to_equal(std::string{"Velocity decreased"});

		expect(note_at(low, 0)->velocity).to_equal(80);
		expect(note_at(high, 0)->velocity).to_equal(100);
	});

	it("changes velocity on the first detent under the automation view's note editor, raising no popup", _ {
		deluge::ui::scenes::spec::UiStackGuard ui_guard;
		ActionLogGuard logs;
		RestoreNoteEditSession restore;
		RealNoteSelectionGuard guard;
		auto f = deluge::ui::scenes::spec::make_synth_song();
		const project::NoteRowAddress one = row_with_notes(0, {{0, 90}});
		root_input::open();
		deluge::gui::ui::note_edit::take(deluge::gui::ui::note_edit::Surface::AUTOMATION_NOTES);
		deluge::ui::scenes::spec::PopupCapture popups;
		const std::array spans{project::NoteSpan{.row = one, .pos = 0, .length = 0}};

		deluge::ui::scenes::spec::turn_notes(spans, {.param = project::NoteParam::VELOCITY, .offset = 1});
		deluge::gui::ui::note_edit::give_up(deluge::gui::ui::note_edit::Surface::AUTOMATION_NOTES);

		expect(note_at(one, 0)->velocity).to_equal(91);
		expect(popups.events().empty()).to_be_true();
	});

	it("shows a note's probability on the first detent and steps it with the popup up", _ {
		deluge::ui::scenes::spec::UiStackGuard ui_guard;
		ActionLogGuard logs;
		RestoreNoteEditSession restore;
		RealNoteSelectionGuard guard;
		auto f = deluge::ui::scenes::spec::make_synth_song();
		const project::NoteRowAddress one = row_with_notes(0, {{0, 90}});
		root_input::open();
		deluge::ui::scenes::spec::PopupCapture popups;
		const std::array spans{project::NoteSpan{.row = one, .pos = 0, .length = 0}};
		const project::NoteParamChange down{.param = project::NoteParam::PROBABILITY, .offset = -1};

		deluge::ui::scenes::spec::turn_notes(spans, down);
		expect(popups.last_popup()).to_equal(std::string{"Probability 100%"});
		expect(note_at(one, 0)->probability).to_equal(project::kProbabilityValueCount);
		deluge::ui::scenes::spec::turn_notes(spans, down);

		expect(popups.last_popup()).to_equal(std::string{"Probability 95%"});
		expect(note_at(one, 0)->probability).to_equal(project::kProbabilityValueCount - 1);
	});

	// Outside the menu's row editor a row turn joins its step only while no time has passed; in the editor a held
	// turn extends it.
	it("files a row turn outside the row editor as a step of its own once time has passed", _ {
		deluge::ui::scenes::spec::UiStackGuard ui_guard;
		ActionLogGuard logs;
		RestoreNoteEditSession restore;
		RealNoteSelectionGuard guard;
		auto f = deluge::ui::scenes::spec::make_synth_song();
		const project::NoteRowAddress one = row_with_notes(0, {{0, 90}});
		root_input::open();
		deluge::ui::scenes::spec::PopupCapture popups;
		deluge::gui::ui::shared_note_edit_session().readout().show("Probability 100%", deluge::ui::scenes::services::ReadoutKind::Probability);
		const int32_t steps = undo_steps();
		const project::RowParamChange down{.param = project::RowParam::PROBABILITY, .offset = -1};

		deluge::ui::scenes::spec::turn_row(one, down);
		deluge::ui::scenes::spec::turn_row(one, down);
		expect(undo_steps()).to_equal(steps + 1);
		AudioEngine::audioSampleTimer += 1;
		deluge::ui::scenes::spec::turn_row(one, down);

		expect(undo_steps()).to_equal(steps + 2);
		expect(static_cast<int32_t>(deluge::bridge::row_at(*currentSong, one)->note_defaults().probability))
		    .to_equal(project::kProbabilityValueCount - 3);
		expect(popups.last_popup()).to_equal(std::string{"Probability 85%"});
	});

	it("extends a row turn's step in the row editor however much time passes", _ {
		deluge::ui::scenes::spec::UiStackGuard ui_guard;
		deluge::ui::scenes::spec::GlobalGuestGuard guest_guard;
		ActionLogGuard logs;
		RestoreNoteEditSession restore;
		RealNoteSelectionGuard guard;
		auto f = deluge::ui::scenes::spec::make_synth_song();
		const project::NoteRowAddress one = row_with_notes(0, {{0, 90}});
		deluge::gui::shell_host::select_shown_row(0);
		expect(open_note_mode_over_clip_view(f, menu::MenuContext::Root::NoteRowEditor)).to_be_true();
		const int32_t steps = undo_steps();
		const project::RowParamChange down{.param = project::RowParam::PROBABILITY, .offset = -1};

		deluge::ui::scenes::spec::turn_row(one, down);
		AudioEngine::audioSampleTimer += 1;
		deluge::ui::scenes::spec::turn_row(one, down);

		expect(undo_steps()).to_equal(steps + 1);
		expect(static_cast<int32_t>(deluge::bridge::row_at(*currentSong, one)->note_defaults().probability))
		    .to_equal(project::kProbabilityValueCount - 2);
	});

	it("steps a row's fill from FILL round to OFF outside the menu's row editor, its notes with it", _ {
		deluge::ui::scenes::spec::UiStackGuard ui_guard;
		ActionLogGuard logs;
		RestoreNoteEditSession restore;
		RealNoteSelectionGuard guard;
		auto f = deluge::ui::scenes::spec::make_synth_song();
		const project::NoteRowAddress one = row_with_notes(0, {{0, 90}, {1, 90}});
		NoteRow* row = deluge::bridge::row_at(*currentSong, one);
		{
			deluge::project::NoteDefaults defaults = row->note_defaults();
			defaults.fill = std::to_underlying(project::FillMode::FILL);
			row->set_note_defaults(defaults);
		}
		root_input::open();
		deluge::ui::scenes::spec::PopupCapture popups;
		deluge::gui::ui::shared_note_edit_session().readout().show("FILL", deluge::ui::scenes::services::ReadoutKind::Fill);

		deluge::ui::scenes::spec::turn_row(one, {.param = project::RowParam::FILL, .offset = 1});

		expect(static_cast<int32_t>(row->note_defaults().fill)).to_equal(std::to_underlying(project::FillMode::OFF));
		expect(note_at(one, 0)->fill).to_equal(std::to_underlying(project::FillMode::OFF));
		expect(note_at(one, 1)->fill).to_equal(std::to_underlying(project::FillMode::OFF));
		expect(popups.last_popup()).to_equal(std::string{"OFF"});
	});

	// The host holds the gestures whole: its object names no instrument clip view member, only the clip screen's
	// shims for the facts that screen shows.
	it("links against no instrument clip view member", _ {
		const std::string object = deluge::test::app_object_dir().string() + "/gui/ui/shell_host/note_edits.cpp.o";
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

	it("reads an existing row's probability, and nothing for a pitch with no row, making no row", _ {
		RestoreNoteEditSession restore;
		RealNoteSelectionGuard guard;
		auto f = deluge::ui::scenes::spec::make_synth_song();
		const project::NoteRowAddress one = row_with_notes(0, {{0, 90}});
		{
			deluge::project::NoteDefaults defaults = deluge::bridge::row_at(*currentSong, one)->note_defaults();
			defaults.probability = 15;
			deluge::bridge::row_at(*currentSong, one)->set_note_defaults(defaults);
		}
		const auto rows = std::ssize(f.clip->noteRows);
		deluge::ui::scenes::bind::NoteEdits& edits = deluge::gui::shell_host::note_edits();

		expect(edits.row_probability(one)).to_equal(std::optional<uint8_t>{15});
		expect(edits.row_probability(pitch_at(3)).has_value()).to_be_false();
		expect(edits.row_iterance(pitch_at(3)).has_value()).to_be_false();
		expect(edits.row_fill(pitch_at(3)).has_value()).to_be_false();
		expect(edits.row_direction(pitch_at(3)).has_value()).to_be_false();
		expect(std::ssize(f.clip->noteRows)).to_equal(rows);
	});

	it("makes a pitch's row on a row write and sets it, in one action", _ {
		deluge::ui::scenes::spec::UiStackGuard ui_guard;
		deluge::ui::scenes::spec::GlobalGuestGuard guest_guard;
		ActionLogGuard logs;
		RestoreNoteEditSession restore;
		RealNoteSelectionGuard guard;
		auto f = deluge::ui::scenes::spec::make_synth_song();
		deluge::gui::shell_host::select_shown_row(3);
		expect(open_note_mode_over_clip_view(f, menu::MenuContext::Root::NoteRowEditor)).to_be_true();
		const project::PitchRow pitch = pitch_at(3);
		const auto rows = std::ssize(f.clip->noteRows);
		const int32_t steps = undo_steps();
		deluge::ui::scenes::bind::NoteEdits& edits = deluge::gui::shell_host::note_edits();

		deluge::ui::scenes::spec::turn_row(pitch, {.param = project::RowParam::PROBABILITY, .offset = 1});

		expect(std::ssize(f.clip->noteRows)).to_equal(rows + 1);
		NoteRow* made = f.clip->getNoteRowForYNote(pitch.pitch);
		expect(made).not_().to_be_null();
		if (made == nullptr) {
			return;
		}
		expect(static_cast<int32_t>(made->note_defaults().probability)).to_equal(project::kProbabilityValueCount);
		// the selection now names the row, so a turn down finds it and lands in the same action
		const std::optional<project::RowAddress> selected = deluge::gui::ui::note_edit::selected_row();
		expect(selected.has_value()).to_be_true();
		if (!selected.has_value()) {
			return;
		}
		expect(std::holds_alternative<project::NoteRowAddress>(*selected)).to_be_true();
		deluge::ui::scenes::spec::turn_row(*selected, {.param = project::RowParam::PROBABILITY, .offset = -1});
		expect(static_cast<int32_t>(made->note_defaults().probability)).to_equal(project::kProbabilityValueCount - 1);
		expect(undo_steps()).to_equal(steps + 1);
		expect(display->hasPopup()).to_be_false();
	});

	it("writes a row's play direction", _ {
		RestoreNoteEditSession restore;
		RealNoteSelectionGuard guard;
		auto f = deluge::ui::scenes::spec::make_synth_song();
		const project::NoteRowAddress one = row_with_notes(0, {{0, 90}});
		deluge::ui::scenes::bind::NoteEdits& edits = deluge::gui::shell_host::note_edits();

		edits.set_row_direction(one, project::SequenceDirection::REVERSE);

		expect(deluge::bridge::row_at(*currentSong, one)->sequenceDirectionMode())
		    .to_equal(project::SequenceDirection::REVERSE);
		expect(edits.row_direction(one)).to_equal(std::optional{project::SequenceDirection::REVERSE});
	});

	it("reads a kit row's direction by its address", _ {
		RestoreNoteEditSession restore;
		auto f = deluge::ui::scenes::spec::make_kit_song();
		f.clip->yScroll = 0;
		(void)deluge::ui::scenes::spec::add_drum<GateDrum>(f);
		NoteRow* row = f.clip->getNoteRowOnScreen(0, currentSong);
		expect(row).not_().to_be_null();
		if (row == nullptr) {
			return;
		}
		const std::optional<project::NoteRowAddress> address = deluge::bridge::address_of(*f.clip, *row);
		expect(address.has_value()).to_be_true();
		if (!address.has_value()) {
			return;
		}

		expect(deluge::gui::shell_host::note_edits().row_direction(*address))
		    .to_equal(std::optional{row->sequenceDirectionMode()});
	});

	it("takes the leaves' reads and writes to the session's targets, and no other call", _ {
		RecordingNoteEdits edits;
		NoteEditSession session;
		const project::NoteRowAddress held{.clip = project::ClipId{1}, .row = project::NoteRowId{2}};
		const project::NoteRowAddress selected{.clip = project::ClipId{1}, .row = project::NoteRowId{3}};
		(void)session.press(EditPress{.x = 3, .y = 1, .row = held, .pos = 48, .delete_on_release = true});
		session.audition_press(2, selected);
		session.take(deluge::ui::scenes::services::NoteSurface::MENU_NOTE_ROW); // as the menu stacked at its root
		const project::NoteSpan target{.row = held, .pos = 48, .length = 0};
		edits.velocities[target] = 77;
		edits.row_iterances[project::RowAddress{selected}] = project::Iterance{2, 0b01};
		menu::MenuContext ctx{};
		ctx.root = menu::MenuContext::Root::NoteRowEditor;
		ctx.ports.note_edits = &edits;
		ctx.ports.note_session = &session;

		expect(nodes::get_note_velocity(ctx)).to_equal(77);
		nodes::adjust_note_velocity(ctx, 2);
		expect(nodes::get_note_row_iterance(ctx)).to_equal(project::Iterance{2, 0b01}.preset_index());
		menu::bindings::write_sequence_direction(ctx, static_cast<int32_t>(project::SequenceDirection::REVERSE));

		expect(edits.calls).to_equal(std::vector<std::string>{
		    "velocity 1.2@48", "change_notes VELOCITY 1.2@48 +2 change", "row_iterance 1.3", "set_row_direction 1.3 reverse"});
		// the turn marked the held note turned, so its release keeps it
		expect(session.presses()[0].has_value()).to_be_true();
		if (session.presses()[0].has_value()) {
			expect(session.presses()[0]->delete_on_release).to_be_false();
		}
	});
});
// clang-format on

DELUGE_SPEC(note_edits_port_spec, note_edits_group)
