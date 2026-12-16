/// @file
/// @brief `gui/ui/shell_note_mode.h` -- the note editor's and note-row editor's routing through the
///        guest, as `SoundEditor` routes them (the pads are `pad_forward_spec.cpp`'s).
///
/// **Against a real `MenuScene` on the global guest's own stack**, because `activeNoteMode()` reads
/// exactly that: `shellHostUI`'s `SceneStack` for the menu's identity, then `menu_context().root`.
///
/// **Through a recording seam, mostly, and why.** The legacy handlers these functions forward into
/// dereference `soundEditor.getCurrentMenuItem()` -- `menuItemNavigationRecord[navigationDepth]`,
/// null under the guest -- on most of their paths: `readValueAgain` (in `handleNoteEditorEditPadAction`,
/// `handleNoteRowEditorMainPadAction`, `handleNoteRowEditorAuditionPadAction` and
/// `handleNoteRowEditorVerticalEncoderAction`), `goUpOneLevel` (in `deselectNoteAndGoUpOneLevel`) and
/// `toggleNoteEditorParamMenu` (in `handleNoteRowEditorMainPadAction`). Each has an `activeNoteMode()` arm ahead of it,
/// and `note_mode_reads_spec.cpp` drives those; no example here takes a handler down one of those paths with the ported
/// menu open. `setNoteModeLegacyCalls` replaces every `instrumentClipView` call with a recorder that answers a settable
/// `ActionResult`, and the routing is pinned through it.
///
/// **Driven for real, and why each is safe:** the two button handlers on the paths that touch no
/// navigation record -- AFFECT_ENTIRE in both modes (`handleNoteEditorButtonAction`'s fall-through;
/// `handleNoteRowEditorButtonAction`'s kit toggle) and every swallowed button. X_ENC and SYNC_SCALING are pinned
/// through the seam only: their `return buttonAction(...)` arm reaches `InstrumentClipView::buttonAction`, whose
/// SYNC_SCALING fill arm asks `noteEditorOpen() || noteRowEditorOpen()` (in `View::buttonAction`) -- one of the reads
/// widened to see the note mode, so it takes the in-editor arm.
///
/// **Not covered here:** that a hook feeds the shell when a function answers `std::nullopt` and not
/// when it answers a value -- `tests/unit/deluge/gui/shell_host_ui_buttons_spec.cpp`'s, against fakes.

#include "gui/ui/shell_host/knob_focus.h"
#include "gui/ui/shell_note_mode.h"

#include "base/notify/dirty_set.h"
#include "definitions_cxx.hpp"
#include "gui/ui/shell_host_ui.h" // shellHostUI
#include "gui/ui/ui.h"            // setRootUILowLevel, nullifyUIs, openUI, clearPendingUIRendering
#include "gui/ui_timer_manager.h"
#include "gui/views/session_root.h"
#include "hid/button.h"
#include "model/clip/instrument_clip.h"
#include "processing/sound/sound_drum.h"

#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/menu_scene.h"
#include "ui/scenes/menu/node_id.h"
#include "ui/scenes/menu/nodes/nodes.h"
#include "ui/scenes/menu/nodes/note.h"
#include "ui/scenes/overlay/param_popup_scene.h"
#include "ui/scenes/registry.h"
#include "ui/shell/scene.h"

#include "support/global_guest_menu.h"
#include "support/root_input.h"
#include "support/song_fixture.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

#include "cppspec.hpp"
#include "support/spec_main.h"

// `gui/ui/ui.cpp`: the pending-grid-render accumulators `uiNeedsRendering` writes, which
// `ui.h` does not export, declared here.
extern uint32_t whichMainRowsNeedRendering;
extern uint32_t whichSideRowsNeedRendering;

using namespace deluge::ui::scenes;
using deluge::gui::ui::NoteModeKind;
using deluge::ui::scenes::menu::MenuContext;
using deluge::ui::scenes::menu::Node;
using deluge::ui::shell::SceneId;
using deluge::ui::shell::SceneKind;
namespace nodes = deluge::ui::scenes::menu::nodes;
namespace button = deluge::hid::button;
namespace guest = deluge::gui::ui;
namespace root_input = deluge::ui::test::root_input;
using deluge::ui::scenes::spec::GlobalGuestGuard;
using deluge::ui::scenes::spec::menu_context_at;
using deluge::ui::scenes::spec::open_menu_on_global_guest_at;
using deluge::ui::scenes::spec::UiStackGuard;

namespace {

using Root = MenuContext::Root;

/// @brief Every root that is neither note root.
constexpr std::array kOtherRoots{Root::Sound,     Root::Drum,        Root::MidiOrCv, Root::MidiDrum,    Root::GateDrum,
                                 Root::AudioClip, Root::Performance, Root::Song,     Root::KitGlobalFx, Root::Settings};

/// @brief Every button `hid/button.h` names.
constexpr std::array kAllButtons{
    button::AFFECT_ENTIRE, button::SESSION_VIEW, button::CLIP_VIEW, button::SYNTH,         button::KIT,
    button::MIDI,          button::CV,           button::KEYBOARD,  button::SCALE_MODE,    button::CROSS_SCREEN_EDIT,
    button::BACK,          button::LOAD,         button::SAVE,      button::LEARN,         button::TAP_TEMPO,
    button::SYNC_SCALING,  button::TRIPLETS,     button::PLAY,      button::RECORD,        button::SHIFT,
    button::MOD7,          button::X_ENC,        button::Y_ENC,     button::MOD_ENCODER_0, button::MOD_ENCODER_1,
    button::SELECT_ENC,    button::TEMPO_ENC,
};

// ---- the recording seam -------------------------------------------------------------------------

/// @brief Which legacy call a recorder stood in for.
enum class Call : uint8_t {
	EditorButton,
	RowButton,
	EditorHorizontal,
	RowHorizontal,
	EditorVertical,
	RowVertical,
	EditorEditPad,
	RowPad,
	ExitEditor,
	ExitRow,
	Count,
};

/// @brief Everything the recorders saw, and what they answer.
struct Recorder {
	std::array<int, static_cast<size_t>(Call::Count)> counts{};
	deluge::hid::Button b = 0;
	bool on = false;
	int32_t offset = 0;
	/// What every recording handler returns.
	ActionResult answer = ActionResult::DEALT_WITH;

	int count(Call c) const { return counts[static_cast<size_t>(c)]; }
	int total() const {
		int n = 0;
		for (int c : counts) {
			n += c;
		}
		return n;
	}
};
Recorder g_rec{};

ActionResult record_button(Call c, deluge::hid::Button b, bool on) {
	g_rec.counts[static_cast<size_t>(c)]++;
	g_rec.b = b;
	g_rec.on = on;
	return g_rec.answer;
}

ActionResult record_turn(Call c, int32_t offset) {
	g_rec.counts[static_cast<size_t>(c)]++;
	g_rec.offset = offset;
	return g_rec.answer;
}

const guest::NoteModeLegacyCalls kRecording{
    .noteEditorButton = [](deluge::hid::Button b, bool on) { return record_button(Call::EditorButton, b, on); },
    .noteRowEditorButton = [](deluge::hid::Button b, bool on) { return record_button(Call::RowButton, b, on); },
    .noteEditorHorizontal = [](int32_t offset) { return record_turn(Call::EditorHorizontal, offset); },
    .noteRowEditorHorizontal = [](int32_t offset) { return record_turn(Call::RowHorizontal, offset); },
    .noteEditorVertical = [](int32_t offset) { return record_turn(Call::EditorVertical, offset); },
    .noteRowEditorVertical = [](int32_t offset) { return record_turn(Call::RowVertical, offset); },
    .noteEditorEditPad = [](int32_t, int32_t, int32_t) { g_rec.counts[static_cast<size_t>(Call::EditorEditPad)]++; },
    .noteRowEditorPad =
        [](int32_t, int32_t, int32_t) {
	        g_rec.counts[static_cast<size_t>(Call::RowPad)]++;
	        return true;
        },
    .exitNoteEditor = [] { g_rec.counts[static_cast<size_t>(Call::ExitEditor)]++; },
    .exitNoteRowEditor = [] { g_rec.counts[static_cast<size_t>(Call::ExitRow)]++; },
};

/// @brief Install the recorders for one example, and put the real calls back however it ends.
struct RecordingCalls {
	RecordingCalls(const RecordingCalls&) = delete;
	RecordingCalls& operator=(const RecordingCalls&) = delete;
	RecordingCalls() {
		g_rec = Recorder{};
		guest::setNoteModeLegacyCalls(&kRecording);
	}
	~RecordingCalls() { guest::setNoteModeLegacyCalls(nullptr); }
};

/// @brief The button handler the mode's own arm names (`SoundEditor::buttonAction`'s note-mode arm).
Call button_call_for(Root root) {
	return root == Root::NoteEditor ? Call::EditorButton : Call::RowButton;
}

} // namespace

// clang-format off
describe note_mode_active("gui::ui::activeNoteMode -- inNoteEditor() / inNoteRowEditor(), for input", $ {
	it("answers the menu's root while the menu is on the guest's stack", _ {
		GlobalGuestGuard guest_guard;
		deluge::ui::scenes::spec::SongFixture fx = deluge::ui::scenes::spec::make_synth_song();

		expect(open_menu_on_global_guest_at(fx, Root::NoteEditor)).to_be_true();
		expect(guest::activeNoteMode()).to_equal(NoteModeKind::NoteEditor);

		GlobalGuestGuard::empty_guest_stack();
		expect(open_menu_on_global_guest_at(fx, Root::NoteRowEditor)).to_be_true();
		expect(guest::activeNoteMode()).to_equal(NoteModeKind::NoteRowEditor);
	});

	it("answers None for every other root on the guest's stack", _ {
		GlobalGuestGuard guest_guard;
		deluge::ui::scenes::spec::SongFixture fx = deluge::ui::scenes::spec::make_synth_song();
		for (Root root : kOtherRoots) {
			GlobalGuestGuard::empty_guest_stack();
			expect(open_menu_on_global_guest_at(fx, root)).to_be_true();
			expect(menu_scene().menu_context().root).to_equal(root);
			expect(guest::activeNoteMode()).to_equal(NoteModeKind::None);
		}
	});

	it("answers None once the menu has left the guest's stack, though menu_context().root still reads "
	   "NoteEditor", _ {
		// `MenuScene::ctx_` outlives the scene's time on the stack (it is replaced only by `open()`
		// and a song swap), so reading the root alone would leave the mode on after the menu is gone.
		GlobalGuestGuard guest_guard;
		deluge::ui::scenes::spec::SongFixture fx = deluge::ui::scenes::spec::make_synth_song();
		expect(open_menu_on_global_guest_at(fx, Root::NoteEditor)).to_be_true();

		expect(shellHostUI.shell().stack().remove(SceneKind::FirstApp)).to_be_true();
		expect(menu_scene().menu_context().root).to_equal(Root::NoteEditor);
		expect(guest::activeNoteMode()).to_equal(NoteModeKind::None);
	});

	it("leaves the mode on under a scene that takes input above the menu, and under one that does not", _ {
		// Legacy's `SoundEditor::inNoteEditor()` reads `menuItemNavigationRecord[0]`,
		// not `getCurrentUI()`, so a UI opened over the sound editor does not switch the mode off --
		// which is why this is "on the stack" and not `menuCurrent`'s `input_top()`.
		GlobalGuestGuard guest_guard;
		deluge::ui::scenes::spec::SongFixture fx = deluge::ui::scenes::spec::make_synth_song();
		expect(open_menu_on_global_guest_at(fx, Root::NoteEditor)).to_be_true();

		// `SceneKind::Loading` is the loading scene the shell registers for itself
		// (`Shell`'s `table_`), and it takes input -- `input_transparent()` is false
		// (`LoadingScene::input_transparent`) -- so with it on top, the menu is on the stack and NOT the input
		// top.
		expect(shellHostUI.shell().stack().push(SceneId{SceneKind::Loading, 0})).to_be_true();
		expect(&shellHostUI.shell().stack().input_top())
		    .not_().to_equal(static_cast<deluge::ui::shell::Scene*>(&menu_scene()));
		expect(guest::activeNoteMode()).to_equal(NoteModeKind::NoteEditor);

		// The mod-encoder value popup, named by its own registration constant
		// (`overlay::kParamPopupSceneKind`) and asserted to BE that scene once pushed, so
		// a registry reorder cannot silently retarget this half at another kind. It is
		// input-transparent (`ParamPopupScene::input_transparent`).
		expect(shellHostUI.shell().stack().push(SceneId{overlay::kParamPopupSceneKind, 0})).to_be_true();
		expect(&shellHostUI.shell().stack().top())
		    .to_equal(static_cast<deluge::ui::shell::Scene*>(&overlay::param_popup_scene()));
		expect(guest::activeNoteMode()).to_equal(NoteModeKind::NoteEditor);
	});

	it("answers None after a song swap resets the menu's context", _ {
		// `MenuScene::on_model_changed`'s `SongSwapped` arm replaces `ctx_` with a default context,
		// whose root is `Settings` (`MenuContext::root`'s default).
		GlobalGuestGuard guest_guard;
		deluge::ui::scenes::spec::SongFixture fx = deluge::ui::scenes::spec::make_synth_song();
		expect(open_menu_on_global_guest_at(fx, Root::NoteRowEditor)).to_be_true();

		deluge::base::notify::DirtySet dirty;
		dirty.raise(deluge::base::notify::Dirty::SongSwapped);
		menu_scene().on_model_changed(dirty);
		expect(shellHostUI.shell().stack().depth()).to_be_greater_than(0u);
		expect(guest::activeNoteMode()).to_equal(NoteModeKind::None);
	});
});

describe note_mode_buttons("gui::ui::forwardNoteButton -- SoundEditor::buttonAction's note arms", $ {
	it("answers nothing outside the note modes, for every button, and calls nothing", _ {
		RecordingCalls recording;
		GlobalGuestGuard guest_guard;
		deluge::ui::scenes::spec::SongFixture fx = deluge::ui::scenes::spec::make_synth_song();
		expect(open_menu_on_global_guest_at(fx, Root::Sound)).to_be_true();

		for (deluge::hid::Button b : kAllButtons) {
			expect(guest::forwardNoteButton(b, true).has_value()).to_be_false();
		}
		expect(g_rec.total()).to_equal(0);
	});

	it("answers nothing in either mode for the six buttons legacy's chain takes first", _ {
		// Six outer `else if` arms of `SoundEditor::buttonAction`, each on the button alone, so each
		// consumes the press before the note-mode arm is reached, inner test or not.
		RecordingCalls recording;
		GlobalGuestGuard guest_guard;
		deluge::ui::scenes::spec::SongFixture fx = deluge::ui::scenes::spec::make_synth_song();
		for (Root root : {Root::NoteEditor, Root::NoteRowEditor}) {
			GlobalGuestGuard::empty_guest_stack();
			expect(open_menu_on_global_guest_at(fx, root)).to_be_true();
			for (deluge::hid::Button b : {button::SELECT_ENC, button::BACK, button::SAVE, button::LEARN,
			                              button::KEYBOARD, button::SESSION_VIEW}) {
				expect(guest::forwardNoteButton(b, true).has_value()).to_be_false();
				expect(guest::forwardNoteButton(b, false).has_value()).to_be_false();
			}
		}
		expect(g_rec.total()).to_equal(0);
	});

	it("answers nothing in either mode for SYNTH, KIT, MIDI and CV -- the column focus is the menu's", _ {
		// Both handlers send these to `soundEditor.getCurrentMenuItem()->buttonAction(...)`
		// (each handler's final `getCurrentMenuItem()->buttonAction` arm), i.e. to the horizontal menu's column
		// focus -- which `MenuScene` owns -- through a record that is null here.
		RecordingCalls recording;
		GlobalGuestGuard guest_guard;
		deluge::ui::scenes::spec::SongFixture fx = deluge::ui::scenes::spec::make_synth_song();
		for (Root root : {Root::NoteEditor, Root::NoteRowEditor}) {
			GlobalGuestGuard::empty_guest_stack();
			expect(open_menu_on_global_guest_at(fx, root)).to_be_true();
			for (deluge::hid::Button b : {button::SYNTH, button::KIT, button::MIDI, button::CV}) {
				expect(guest::forwardNoteButton(b, true).has_value()).to_be_false();
			}
		}
		expect(g_rec.total()).to_equal(0);
	});

	it("answers nothing in either mode for PLAY, SHIFT and both gold-knob pushes", _ {
		// Each handler's PLAY, SHIFT and gold-knob arm answers `NOT_DEALT_WITH`, which is what the guest's own fed path
		// already returns -- so feeding them loses nothing legacy's answer carried.
		RecordingCalls recording;
		GlobalGuestGuard guest_guard;
		deluge::ui::scenes::spec::SongFixture fx = deluge::ui::scenes::spec::make_synth_song();
		for (Root root : {Root::NoteEditor, Root::NoteRowEditor}) {
			GlobalGuestGuard::empty_guest_stack();
			expect(open_menu_on_global_guest_at(fx, root)).to_be_true();
			for (deluge::hid::Button b : {button::PLAY, button::SHIFT, button::MOD_ENCODER_0, button::MOD_ENCODER_1}) {
				expect(guest::forwardNoteButton(b, true).has_value()).to_be_false();
			}
		}
		expect(g_rec.total()).to_equal(0);
	});

	it("forwards X_ENC and SYNC_SCALING to the mode's own handler with the press's arguments, and "
	   "returns its result", _ {
		// Both handlers' X_ENC and SYNC_SCALING arm is `return buttonAction(b, on)`
		// -- `InstrumentClipView::buttonAction`, whose answer is the handler's answer. Seam only: see
		// the file's note on `View::buttonAction`.
		RecordingCalls recording;
		GlobalGuestGuard guest_guard;
		deluge::ui::scenes::spec::SongFixture fx = deluge::ui::scenes::spec::make_synth_song();
		for (Root root : {Root::NoteEditor, Root::NoteRowEditor}) {
			GlobalGuestGuard::empty_guest_stack();
			expect(open_menu_on_global_guest_at(fx, root)).to_be_true();
			for (deluge::hid::Button b : {button::X_ENC, button::SYNC_SCALING}) {
				g_rec = Recorder{};
				g_rec.answer = ActionResult::NOT_DEALT_WITH;
				const std::optional<ActionResult> pressed = guest::forwardNoteButton(b, true);
				expect(pressed.value_or(ActionResult::DEALT_WITH)).to_equal(ActionResult::NOT_DEALT_WITH);
				expect(g_rec.count(button_call_for(root))).to_equal(1);
				expect(g_rec.total()).to_equal(1);
				expect(g_rec.b).to_equal(b);
				expect(g_rec.on).to_be_true();

				g_rec.answer = ActionResult::ACTIONED_AND_CAUSED_CHANGE;
				const std::optional<ActionResult> released = guest::forwardNoteButton(b, false);
				expect(released.value_or(ActionResult::DEALT_WITH)).to_equal(ActionResult::ACTIONED_AND_CAUSED_CHANGE);
				expect(g_rec.on).to_be_false();
			}
		}
	});

	it("forwards every other button to the mode's own handler -- AFFECT_ENTIRE, CROSS_SCREEN and SCALE "
	   "included", _ {
		// Site 3: `SoundEditor::buttonAction`'s AFFECT_ENTIRE arm is guarded on `!inNoteEditor() &&
		// !inNoteRowEditor()`, so in either mode the button falls to the handler like every button no
		// earlier arm names.
		RecordingCalls recording;
		GlobalGuestGuard guest_guard;
		deluge::ui::scenes::spec::SongFixture fx = deluge::ui::scenes::spec::make_synth_song();
		for (Root root : {Root::NoteEditor, Root::NoteRowEditor}) {
			GlobalGuestGuard::empty_guest_stack();
			expect(open_menu_on_global_guest_at(fx, root)).to_be_true();
			for (deluge::hid::Button b : {button::AFFECT_ENTIRE, button::CROSS_SCREEN_EDIT, button::SCALE_MODE,
			                              button::CLIP_VIEW, button::LOAD, button::TAP_TEMPO, button::TRIPLETS,
			                              button::RECORD, button::Y_ENC, button::TEMPO_ENC}) {
				g_rec = Recorder{};
				expect(guest::forwardNoteButton(b, true).has_value()).to_be_true();
				expect(g_rec.count(button_call_for(root))).to_equal(1);
				expect(g_rec.total()).to_equal(1);
				expect(g_rec.b).to_equal(b);
			}
		}
	});

	it("the note editor's real handler swallows AFFECT_ENTIRE on a kit: DEALT_WITH, affectEntire untouched", _ {
		// `handleNoteEditorButtonAction` names no AFFECT_ENTIRE arm and falls to
		// its final swallow.
		GlobalGuestGuard guest_guard;
		deluge::ui::scenes::spec::SongFixture fx = deluge::ui::scenes::spec::make_kit_song();
		(void)deluge::ui::scenes::spec::add_drum<SoundDrum>(fx);
		fx.clip->affectEntire = false;
		root_input::open(); // the scene holds the clip the handlers act on
		expect(open_menu_on_global_guest_at(fx, Root::NoteEditor)).to_be_true();

		const std::optional<ActionResult> result = guest::forwardNoteButton(button::AFFECT_ENTIRE, true);
		root_input::tick();
		expect(result.has_value()).to_be_true();
		if (result.has_value()) {
			expect(*result).to_equal(ActionResult::DEALT_WITH);
		}
		expect(fx.clip->affectEntire).to_be_false();
	});

	it("the note-row editor's real handler toggles a kit clip's affectEntire on the press, not the release", _ {
		// `handleNoteRowEditorButtonAction`: `if (on && b == AFFECT_ENTIRE)`, then `if (KIT) { affectEntire = !affectEntire;
		// deluge::gui::shell_host::focus_knobs_on(clip); }`, and `DEALT_WITH`.
		GlobalGuestGuard guest_guard;
		deluge::ui::scenes::spec::SongFixture fx = deluge::ui::scenes::spec::make_kit_song();
		(void)deluge::ui::scenes::spec::add_drum<SoundDrum>(fx);
		fx.clip->affectEntire = false;
		root_input::open(); // the scene holds the clip the handlers act on
		expect(open_menu_on_global_guest_at(fx, Root::NoteRowEditor)).to_be_true();

		std::optional<ActionResult> result = guest::forwardNoteButton(button::AFFECT_ENTIRE, true);
		root_input::tick();
		expect(result.has_value()).to_be_true();
		if (result.has_value()) {
			expect(*result).to_equal(ActionResult::DEALT_WITH);
		}
		expect(fx.clip->affectEntire).to_be_true();

		result = guest::forwardNoteButton(button::AFFECT_ENTIRE, false);
		root_input::tick();
		expect(result.has_value()).to_be_true();
		if (result.has_value()) {
			expect(*result).to_equal(ActionResult::DEALT_WITH);
		}
		expect(fx.clip->affectEntire).to_be_true();

		result = guest::forwardNoteButton(button::AFFECT_ENTIRE, true);
		root_input::tick();
		expect(result.has_value()).to_be_true();
		if (result.has_value()) {
			expect(*result).to_equal(ActionResult::DEALT_WITH);
		}
		expect(fx.clip->affectEntire).to_be_false();
	});

	it("the note-row editor's real handler leaves a synth clip's affectEntire alone", _ {
		// Control for the example above, varying the output type: the `KIT` test.
		GlobalGuestGuard guest_guard;
		deluge::ui::scenes::spec::SongFixture fx = deluge::ui::scenes::spec::make_synth_song();
		fx.clip->affectEntire = false;
		root_input::open(); // the scene holds the clip the handlers act on
		expect(open_menu_on_global_guest_at(fx, Root::NoteRowEditor)).to_be_true();

		const std::optional<ActionResult> result = guest::forwardNoteButton(button::AFFECT_ENTIRE, true);
		root_input::tick();
		expect(result.has_value()).to_be_true();
		if (result.has_value()) {
			expect(*result).to_equal(ActionResult::DEALT_WITH);
		}
		expect(fx.clip->affectEntire).to_be_false();
	});

	it("the real handlers swallow any other button in both modes: DEALT_WITH", _ {
		// Each handler's final swallow. None of these reaches a navigation-record read: the only arms above either
		// return are SYNTH/KIT/MIDI/CV, X_ENC/SYNC_SCALING, PLAY/SHIFT/MOD and the kit toggle.
		GlobalGuestGuard guest_guard;
		deluge::ui::scenes::spec::SongFixture fx = deluge::ui::scenes::spec::make_synth_song();
		for (Root root : {Root::NoteEditor, Root::NoteRowEditor}) {
			GlobalGuestGuard::empty_guest_stack();
			root_input::open(); // the scene holds the clip the handlers act on
			expect(open_menu_on_global_guest_at(fx, root)).to_be_true();
			for (deluge::hid::Button b : {button::CROSS_SCREEN_EDIT, button::SCALE_MODE, button::CLIP_VIEW,
			                              button::LOAD, button::TAP_TEMPO, button::TRIPLETS, button::RECORD,
			                              button::Y_ENC, button::TEMPO_ENC}) {
				const std::optional<ActionResult> result = guest::forwardNoteButton(b, true);
				root_input::tick();
				root_input::tick();
				expect(result.has_value()).to_be_true();
				if (result.has_value()) {
					expect(*result).to_equal(ActionResult::DEALT_WITH);
				}
			}
		}
	});

	it("through the guest's own hook: AFFECT_ENTIRE in the note-row editor on a kit is the handler's", _ {
		// End to end in the one binary where every half is real: `ShellHostUI::buttonAction` ->
		// `forwardNoteButton` -> `handleNoteRowEditorButtonAction`.
		GlobalGuestGuard guest_guard;
		deluge::ui::scenes::spec::SongFixture fx = deluge::ui::scenes::spec::make_kit_song();
		(void)deluge::ui::scenes::spec::add_drum<SoundDrum>(fx);
		fx.clip->affectEntire = false;
		root_input::open(); // the scene holds the clip the handlers act on
		expect(open_menu_on_global_guest_at(fx, Root::NoteRowEditor)).to_be_true();

		expect(shellHostUI.buttonAction(button::AFFECT_ENTIRE, true)).to_equal(ActionResult::DEALT_WITH);
		root_input::tick();
		expect(fx.clip->affectEntire).to_be_true();
	});
});

describe note_mode_encoders("gui::ui::forwardNote*Encoder -- SoundEditor's two encoder hooks' note arms", $ {
	it("answers nothing for either encoder outside the note modes, and calls nothing", _ {
		// `SoundEditor::horizontalEncoderAction` and `verticalEncoderAction` test the note modes first in each hook; neither holds.
		RecordingCalls recording;
		GlobalGuestGuard guest_guard;
		deluge::ui::scenes::spec::SongFixture fx = deluge::ui::scenes::spec::make_synth_song();
		expect(open_menu_on_global_guest_at(fx, Root::Sound)).to_be_true();

		expect(guest::forwardNoteHorizontalEncoder(1).has_value()).to_be_false();
		expect(guest::forwardNoteVerticalEncoder(-1).has_value()).to_be_false();
		expect(g_rec.total()).to_equal(0);
	});

	it("forwards a horizontal turn to the mode's own handler and returns its result, "
	   "whichever it is", _ {
		RecordingCalls recording;
		GlobalGuestGuard guest_guard;
		deluge::ui::scenes::spec::SongFixture fx = deluge::ui::scenes::spec::make_synth_song();
		for (Root root : {Root::NoteEditor, Root::NoteRowEditor}) {
			GlobalGuestGuard::empty_guest_stack();
			expect(open_menu_on_global_guest_at(fx, root)).to_be_true();
			g_rec = Recorder{};
			g_rec.answer = ActionResult::NOT_DEALT_WITH;

			const std::optional<ActionResult> result = guest::forwardNoteHorizontalEncoder(-3);
			expect(result.value_or(ActionResult::DEALT_WITH)).to_equal(ActionResult::NOT_DEALT_WITH);
			expect(g_rec.count(root == Root::NoteEditor ? Call::EditorHorizontal : Call::RowHorizontal)).to_equal(1);
			expect(g_rec.total()).to_equal(1);
			expect(g_rec.offset).to_equal(int32_t(-3));
		}
	});

	it("forwards a vertical turn, with inCardRoutine, to the mode's own handler and returns its result", _ {
		RecordingCalls recording;
		GlobalGuestGuard guest_guard;
		deluge::ui::scenes::spec::SongFixture fx = deluge::ui::scenes::spec::make_synth_song();
		for (Root root : {Root::NoteEditor, Root::NoteRowEditor}) {
			GlobalGuestGuard::empty_guest_stack();
			expect(open_menu_on_global_guest_at(fx, root)).to_be_true();
			const Call call = root == Root::NoteEditor ? Call::EditorVertical : Call::RowVertical;

			g_rec = Recorder{};
			g_rec.answer = ActionResult::NOT_DEALT_WITH;
			std::optional<ActionResult> result = guest::forwardNoteVerticalEncoder(2);
			expect(result.value_or(ActionResult::DEALT_WITH)).to_equal(ActionResult::NOT_DEALT_WITH);
			expect(g_rec.count(call)).to_equal(1);
			expect(g_rec.total()).to_equal(1);
			expect(g_rec.offset).to_equal(int32_t(2));

			g_rec.answer = ActionResult::ACTIONED_AND_CAUSED_CHANGE;
			result = guest::forwardNoteVerticalEncoder(-1);
			expect(result.value_or(ActionResult::DEALT_WITH)).to_equal(ActionResult::ACTIONED_AND_CAUSED_CHANGE);
			expect(g_rec.count(call)).to_equal(2);
		}
	});
});

describe note_mode_exit("gui::ui::exitNoteModeBeforeClose -- SoundEditor::exitCompletely's note arms", $ {
	it("calls exitNoteEditor for the note editor and exitNoteRowEditor for the note-row editor, once each", _ {
		RecordingCalls recording;
		GlobalGuestGuard guest_guard;
		deluge::ui::scenes::spec::SongFixture fx = deluge::ui::scenes::spec::make_synth_song();

		expect(open_menu_on_global_guest_at(fx, Root::NoteEditor)).to_be_true();
		guest::exitNoteModeBeforeClose();
		expect(g_rec.count(Call::ExitEditor)).to_equal(1);
		expect(g_rec.total()).to_equal(1);

		GlobalGuestGuard::empty_guest_stack();
		expect(open_menu_on_global_guest_at(fx, Root::NoteRowEditor)).to_be_true();
		guest::exitNoteModeBeforeClose();
		expect(g_rec.count(Call::ExitRow)).to_equal(1);
		expect(g_rec.total()).to_equal(2);
	});

	it("calls neither on any other root", _ {
		RecordingCalls recording;
		GlobalGuestGuard guest_guard;
		deluge::ui::scenes::spec::SongFixture fx = deluge::ui::scenes::spec::make_synth_song();
		for (Root root : kOtherRoots) {
			GlobalGuestGuard::empty_guest_stack();
			expect(open_menu_on_global_guest_at(fx, root)).to_be_true();
			guest::exitNoteModeBeforeClose();
		}
		expect(g_rec.total()).to_equal(0);
	});

	it("still calls the root's exit once the menu has left the guest's stack -- which is where closeGuest "
	   "calls it", _ {
		// `ShellHostUI::exitUI` pops before it calls `closeGuest`, and `timerCallback` calls it only on
		// an empty stack: keyed on `activeNoteMode()`, this would never fire from either.
		RecordingCalls recording;
		GlobalGuestGuard guest_guard;
		deluge::ui::scenes::spec::SongFixture fx = deluge::ui::scenes::spec::make_synth_song();
		expect(open_menu_on_global_guest_at(fx, Root::NoteEditor)).to_be_true();
		expect(shellHostUI.shell().stack().remove(SceneKind::FirstApp)).to_be_true();
		expect(guest::activeNoteMode()).to_equal(NoteModeKind::None);

		guest::exitNoteModeBeforeClose();
		expect(g_rec.count(Call::ExitEditor)).to_equal(1);
		expect(g_rec.total()).to_equal(1);
	});

	it("repaints the guest's main rows after the note editor's exit, as legacy's arm repaints its own, and "
	   "not after the note-row editor's", _ {
		// `SoundEditor::exitCompletely`: `uiNeedsRendering(this, 0xFFFFFFFF, 0)`, where `this` is the menu
		// UI that is about to close -- the guest, here. The note-row arm has no repaint. The
		// recorder stands in for `exitNoteEditor`, so its own `uiNeedsRendering(this, ...)`
		// is not what sets the rows below.
		RecordingCalls recording;
		UiStackGuard ui_guard;
		GlobalGuestGuard guest_guard;
		deluge::ui::scenes::spec::SongFixture fx = deluge::ui::scenes::spec::make_synth_song();
		setRootUILowLevel(&sessionView);

		// The guest on `uiNavigationHierarchy`, the way production leaves it -- `menu_actions_spec.cpp`'s
		// `open_global_guest_on_ui_stack`: `openUI` runs `opened()` itself.
		const Node* const roots[] = {&nodes::note_editor_root};
		(void)menu::assign_node_ids(roots);
		menu_scene().open(nodes::note_editor_root, menu_context_at(fx, Root::NoteEditor));
		shellHostUI.setInitialScene(SceneId{SceneKind::FirstApp, menu::node_id(nodes::note_editor_root)});
		expect(openUI(&shellHostUI)).to_be_true();

		clearPendingUIRendering();
		guest::exitNoteModeBeforeClose();
		expect(whichMainRowsNeedRendering).to_equal(0xFFFFFFFFu);
		expect(whichSideRowsNeedRendering).to_equal(0u);

		menu_scene().open(nodes::note_row_editor_root, menu_context_at(fx, Root::NoteRowEditor));
		clearPendingUIRendering();
		guest::exitNoteModeBeforeClose();
		expect(g_rec.count(Call::ExitRow)).to_equal(1);
		expect(whichMainRowsNeedRendering).to_equal(0u);
		expect(whichSideRowsNeedRendering).to_equal(0u);
		clearPendingUIRendering();
	});
});
// clang-format on

DELUGE_SPEC(note_mode_spec, note_mode_active, note_mode_buttons, note_mode_encoders, note_mode_exit)
