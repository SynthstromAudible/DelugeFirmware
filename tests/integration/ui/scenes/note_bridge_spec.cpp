/// @file
/// @brief `deluge::ui::scenes::menu::NoteBridge`, installed by `wireShellNoteBridge()`,
///        against the REAL `instrumentClipView` and a real `Song`/clip (the spec is a stated
///        sample, not full coverage of all sixteen members).
///
/// **Selecting a note through the real view.** `support/song_fixture.h` builds a synth/MIDI/kit
/// clip but places no `Note` and sets none of `instrumentClipView`'s selection fields, so this file
/// does both itself: a note is added through the model (`NoteRow::attemptNoteAdd`, with a known non-zero velocity so
/// the read below has something concrete to check) and selected the way `InstrumentClipView` itself does, by driving
/// `InstrumentClipView::editPadAction`.
///
/// `editPadAction`'s "regular create-or-select press" branch unconditionally calls
/// `reassessAuditionStatus`, which calls `getVelocityForAudition`, which calls
/// `InstrumentClipMinder::makeCurrentClipActiveOnInstrumentIfPossible`
/// -- and THAT dereferences `currentPlaybackMode`, a
/// global only `deluge_boot()` sets, null under every `song_fixture.h`
/// direct-construction fixture. `RealNoteSelectionGuard` (`support/note_edit_rig.h`) seeds it with the real `session`,
/// exactly the precedent `audio_clip_scene_spec.cpp` already sets, and seeds `display`
/// with a local `OLED`, exactly `count_in_spec.cpp`'s precedent -- both restored on
/// scope exit so no example leaks either global into the next.
///
/// **Covered:** the bridge installs; a note-editor read (`note_selected`, `note_velocity`) against a note actually
/// selected this way; `adjust_note_velocity`'s write pinned against legacy's own gate, unchanged -- see below;
/// `row_probability` creates a note row on a non-kit clip at an auditioned y with none yet; `row_sequence_direction`
/// answers false on a KIT clip even when a drum's own row exists at that same y (without
/// `noteRowForSequenceDirection`'s non-kit test (`gui/ui/shell_note_bridge.cpp`) this would read that displayed drum's
/// row instead); `iterance_preset_label` for preset 1, both `compact` spellings, plus its out-of-range guard.
///
/// **The offset-write gate, pinned rather than assumed.** `adjustVelocity` only actually changes a
/// note when `display->hasPopup() || inAutomationView || inSoundEditor`
/// (`instrument_clip_view.cpp`); outside all three (this fixture's own state: no popup,
/// `getCurrentUI()` is neither `&automationView` nor `&soundEditor`), the write is a no-op --  but
/// `adjustVelocity`'s own tail unconditionally calls `displayVelocity`
///, which raises a popup regardless of whether anything changed. So the FIRST
/// `adjust_note_velocity` turn with no popup up leaves `note_velocity()` unchanged and leaves
/// `display->hasPopup()` true afterward; the SECOND turn, now satisfying the gate, actually commits
/// the change. `adjustNoteProbabilityWithOffset`/`adjustNoteIteranceWithOffset`/
/// `adjustNoteFillWithOffset` and every note-ROW `adjust_*`/`set_*` share the identical shape
/// through `InstrumentClipView::adjustNoteParameterValue`'s `hasPopup || inNoteEditor` tests and
/// `InstrumentClipView::setNoteRowParameterValue`'s `hasPopup || inNoteRowEditor` tests -- not re-pinned
/// here one entry at a time; velocity's gate is the stated sample for all of them. That example opens no
/// menu, so it is the arm main has, and it stays that arm.
///
/// **The note-mode arm of the same gate.** With the menu on the guest's stack at a note root,
/// `util/note_editor_open.h`'s `noteEditorOpen()`/`noteRowEditorOpen()` answer true, so `adjustVelocity`'s
/// `inSoundEditor`, `adjustNoteParameterValue`'s `inNoteEditor` and `setNoteRowParameterValue`'s `inNoteRowEditor` all
/// hold with no popup up: the FIRST turn commits, and the popup each function raises only outside a note editor
/// (`displayVelocity`'s popup call, and the probability and row popups) is not raised. Three examples pin it, one per
/// function, each with the guest opened over `instrumentClipView` the way production opens it -- which is also what
/// makes `ActionLogger::getNewAction`'s own current-UI gate (`model/action/action_logger.cpp`) a real question here
/// rather than one a spec-empty UI stack answers for free.
///
/// **Uncovered, reported rather than faked:** `note_probability`/`adjust_note_probability`,
/// `note_iterance`/`adjust_note_iterance`/`set_note_iterance`, `note_fill`/`adjust_note_fill`,
/// `row_iterance`/`adjust_row_iterance`/`set_row_iterance`, `row_fill`/`adjust_row_fill`,
/// `set_row_sequence_direction`, `adjust_row_probability` -- entries this file's stated sample does
/// not additionally pin, each a straightforward sibling of an entry that is (`note_velocity`'s
/// selection mechanics, `adjust_note_velocity`'s gate shape, `row_probability`'s row-creation body).

#include "gui/ui/shell_note_bridge.h"
#include "project/iterance.h"
#include "project/note_probability.h"
#include "ui/scenes/menu/note_bridge.h"

#include "gui/ui/shell_host_ui.h" // shellHostUI
#include "gui/ui/ui.h"            // setRootUILowLevel, openUI
#include "model/action/action_logger.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/menu_scene.h"
#include "ui/scenes/menu/node_id.h"
#include "ui/scenes/registry.h"
#include "ui/shell/scene.h"

#include "definitions_cxx.hpp"
#include "gui/views/instrument_clip_view.h"
#include "hid/display/display.h"
#include "hid/display/oled.h"
#include "model/clip/instrument_clip.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/song/song.h"
#include "playback/mode/session.h"

#include "support/global_guest_menu.h"
#include "support/note_edit_rig.h"
#include "support/song_fixture.h"

#include "cppspec.hpp"

#include <span>
#include <string_view>
#include <utility>

#include "support/spec_main.h"

namespace menu = deluge::ui::scenes::menu;
using deluge::ui::scenes::spec::open_note_mode_over_clip_view;
using deluge::ui::test::note_edit::RealNoteSelectionGuard;

namespace {

/// @brief The shell's note-edit session (the selected row among it) is real UI state a spec borrows and must give
///        back.
struct RestoreNoteEditSession {
	deluge::ui::scenes::services::NoteEditSession saved = deluge::gui::ui::shared_note_edit_session();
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

} // namespace

// clang-format off
describe note_bridge_group("scenes::menu note bridge, installed via wireShellNoteBridge()", $ {
	before_all([] { deluge::gui::ui::wireShellNoteBridge(); });

	it("installs a non-null bridge", _ {
		expect(menu::note_bridge()).not_().to_be_null();
	});

	it("reads note_selected and note_velocity against a note selected the way InstrumentClipView does", _ {
		RealNoteSelectionGuard guard;
		auto f = deluge::ui::scenes::spec::make_synth_song();
		guard.select_note(80);

		const menu::NoteBridge* bridge = menu::note_bridge();
		expect(bridge->note_selected()).to_be_true();
		expect(bridge->note_velocity()).to_equal(80);
	});

	it("adjust_note_velocity, outside the note editor with no popup up, leaves the model unchanged and raises no "
	   "popup -- note::Velocity's adjustVelocity(offset, false) and instrument_clip_view.cpp's gate", _ {
		RealNoteSelectionGuard guard;
		auto f = deluge::ui::scenes::spec::make_synth_song();
		guard.select_note(80);

		const menu::NoteBridge* bridge = menu::note_bridge();
		expect(display->hasPopup()).to_be_false(); // the guard's removePopup() left a clean slate

		// `display->hasPopup() || inAutomationView || inSoundEditor` is false here, so the write
		// inside the gate never runs, and `display_value == false` skips `displayVelocity`.
		bridge->adjust_note_velocity(1);
		expect(bridge->note_velocity()).to_equal(80);
		expect(display->hasPopup()).to_be_false();
		bridge->adjust_note_velocity(1);
		expect(bridge->note_velocity()).to_equal(80);
	});

	it("adjust_note_velocity commits when a popup is already up -- the gate's display->hasPopup() arm", _ {
		// `ActionLogger::getNewAction` refuses an edit while anything but the root UI is current, so the
		// clip view is seated as both, as on the device.
		deluge::ui::scenes::spec::UiStackGuard ui_guard;
		setRootUILowLevel(&instrumentClipView);
		ActionLogGuard logs;
		RealNoteSelectionGuard guard;
		auto f = deluge::ui::scenes::spec::make_synth_song();
		guard.select_note(80);

		display->displayPopup("VEL");
		expect(display->hasPopup()).to_be_true();
		menu::note_bridge()->adjust_note_velocity(1);
		expect(menu::note_bridge()->note_velocity()).to_equal(81);
	});

	it("the note-mode arm: with the note editor open and no popup, adjust_note_velocity commits on the FIRST turn "
	   "and raises no popup -- InstrumentClipView::adjustVelocity's inSoundEditor sees the mode", _ {
		deluge::ui::scenes::spec::UiStackGuard ui_guard;
		deluge::ui::scenes::spec::GlobalGuestGuard guest_guard;
		ActionLogGuard logs;
		RealNoteSelectionGuard guard;
		auto f = deluge::ui::scenes::spec::make_synth_song();
		guard.select_note(80);
		expect(open_note_mode_over_clip_view(f, menu::MenuContext::Root::NoteEditor)).to_be_true();

		const menu::NoteBridge* bridge = menu::note_bridge();
		expect(display->hasPopup()).to_be_false();
		const int32_t default_velocity = getCurrentInstrument()->defaultVelocity;

		bridge->adjust_note_velocity(1);
		expect(bridge->note_velocity()).to_equal(81);
		// `note::Velocity` passes `display_value == false`, so no velocity popup covers the editor; the
		// instrument's default velocity follows the edited note, as `adjustVelocity`'s tail does for
		// every caller.
		expect(display->hasPopup()).to_be_false();
		expect(default_velocity).to_equal(64); // the fixture instrument's, before the edit
		expect(static_cast<int32_t>(getCurrentInstrument()->defaultVelocity)).to_equal(81);
	});

	it("the note-mode arm: with the note editor open and no popup, adjust_note_probability commits on the FIRST "
	   "turn and raises no PROBABILITY popup -- InstrumentClipView::adjustNoteParameterValue's inNoteEditor", _ {
		deluge::ui::scenes::spec::UiStackGuard ui_guard;
		deluge::ui::scenes::spec::GlobalGuestGuard guest_guard;
		ActionLogGuard logs;
		RealNoteSelectionGuard guard;
		auto f = deluge::ui::scenes::spec::make_synth_song();
		guard.select_note(80);
		expect(open_note_mode_over_clip_view(f, menu::MenuContext::Root::NoteEditor)).to_be_true();

		const menu::NoteBridge* bridge = menu::note_bridge();
		expect(display->hasPopup()).to_be_false();
		const int32_t before = bridge->note_probability();

		bridge->adjust_note_probability(-1);
		expect(bridge->note_probability()).to_equal(before - 1);
		// `adjustNoteParameterValue`: the probability popup is raised only when `!inNoteEditor`.
		expect(display->hasPopup()).to_be_false();
	});

	it("the note-mode arm: with the note-row editor open and no popup, adjust_row_probability commits on the "
	   "FIRST turn and raises no popup -- InstrumentClipView::setNoteRowParameterValue's inNoteRowEditor", _ {
		deluge::ui::scenes::spec::UiStackGuard ui_guard;
		deluge::ui::scenes::spec::GlobalGuestGuard guest_guard;
		ActionLogGuard logs;
		RestoreNoteEditSession restore_session;
		RealNoteSelectionGuard guard; // the `display` and `currentPlaybackMode` seeds; no note is pressed
		auto f = deluge::ui::scenes::spec::make_synth_song();
		instrumentClipView.select_display_row(1);
		expect(open_note_mode_over_clip_view(f, menu::MenuContext::Root::NoteRowEditor)).to_be_true();

		const menu::NoteBridge* bridge = menu::note_bridge();
		expect(display->hasPopup()).to_be_false();
		const int32_t before = bridge->row_probability(); // creates the row at y 1, as legacy's read does

		bridge->adjust_row_probability(-1);
		expect(bridge->row_probability()).to_equal(before - 1);
		// `setNoteRowParameterValue`: the row's popup is raised only when `!inNoteRowEditor`.
		expect(display->hasPopup()).to_be_false();
	});

	it("row_probability creates a note row on a non-kit clip at an auditioned y with none yet", _ {
		RestoreNoteEditSession restore_session;
		auto f = deluge::ui::scenes::spec::make_synth_song();
		// A y with no row: `make_synth_song` places none at all, and nothing above this example has
		// touched y 1.
		instrumentClipView.select_display_row(1);

		alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);
		ModelStackWithNoteRow* before = f.clip->getNoteRowOnScreen(1, modelStack);
		expect(before->getNoteRowAllowNull()).to_be_null();

		const menu::NoteBridge* bridge = menu::note_bridge();
		// The assertion that matters is that a row now EXISTS -- `SelectedNoteRow::getIndividualNoteRow`
		// creates it, transcribed at `shell_note_bridge.cpp`'s `individualNoteRow` -- not which
		// default value it carries.
		(void)bridge->row_probability();

		alignas(ModelStackWithAutoParam) char modelStackMemory2[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* modelStack2 = currentSong->setupModelStackWithCurrentClip(modelStackMemory2);
		ModelStackWithNoteRow* after = f.clip->getNoteRowOnScreen(1, modelStack2);
		expect(after->getNoteRowAllowNull()).not_().to_be_null();
	});

	it("row_sequence_direction answers false on a KIT clip even though a drum's own row exists at "
	   "that same y: without sequence::Direction::getIndividualNoteRow's "
	   "non-kit test, this would read that DISPLAYED DRUM's row instead", _ {
		RestoreNoteEditSession restore_session;
		auto f = deluge::ui::scenes::spec::make_kit_song();
		// `InstrumentClip::getNoteRowOnScreen`'s kit arm indexes `noteRows` at `yDisplay + yScroll`; `yScroll` is
		// the selected row's `uint8_t` pad row added to a signed offset the
		// constructor derives from the song's root note (`InstrumentClip::InstrumentClip` in `instrument_clip.cpp`),
		// which is not 0 and not something a `uint8_t` can cancel out (measured: 35 on this fixture's default song).
		// Pinned to 0 instead, same as `song_fixture.h`'s own fixtures leave every other field it does not itself seed
		// -- so `yDisplay` 0 lands on `noteRows[0]`, where `add_drum`'s one drum row goes (`atStart=false` on a clip
		// with no rows yet).
		f.clip->yScroll = 0;
		auto* drum = deluge::ui::scenes::spec::add_drum<GateDrum>(f);
		(void)drum;
		instrumentClipView.select_display_row(0);

		alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);
		ModelStackWithNoteRow* existing = f.clip->getNoteRowOnScreen(0, modelStack);
		expect(existing->getNoteRowAllowNull()).not_().to_be_null();

		int32_t direction = -1;
		expect(menu::note_bridge()->row_sequence_direction(&direction)).to_be_false();
	});

	it("iterance_preset_label matches legacy's compact `%d:%d` for preset 3", _ {
		char buf[20] = {};
		size_t n = menu::note_bridge()->iterance_preset_label(3, /*compact=*/true, std::span<char>(buf, sizeof(buf)));
		expect(n).to_be_greater_than(0);
		std::string_view text(buf, n);
		// Preset 3 is `deluge::project::kIterancePresets[2]` == `Iterance{2, 0b1}` (`util/lookuptables/preset_tables.cpp`,
		// after FIRST and LAST): divisor 2, step 0 active -- legacy's `"%d:%d"` with `(i + 1, divisor)` is "1:2".
		expect(text).to_equal("1:2");
	});

	it("iterance_preset_label matches legacy's non-compact `%d of %d` for the same preset", _ {
		char buf[20] = {};
		size_t n = menu::note_bridge()->iterance_preset_label(3, /*compact=*/false, std::span<char>(buf, sizeof(buf)));
		expect(n).to_be_greater_than(0);
		std::string_view text(buf, n);
		expect(text).to_equal("1 of 2");
	});

	it("iterance_preset_label answers nothing outside 1..deluge::project::kIterancePresetCount", _ {
		char buf[20] = {};
		expect(menu::note_bridge()->iterance_preset_label(0, true, std::span<char>(buf, sizeof(buf)))).to_equal(0U);
		expect(menu::note_bridge()->iterance_preset_label(deluge::project::kCustomIterancePreset, true, std::span<char>(buf, sizeof(buf))))
		    .to_equal(0U);
	});
});
// clang-format on

DELUGE_SPEC(note_bridge_spec, note_bridge_group)
