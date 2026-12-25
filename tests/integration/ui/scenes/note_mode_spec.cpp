/// @file
/// @brief The note editor's and note-row editor's input through the guest: which of `SoundEditor`'s note modes is on
///        (`gui/ui/shell_note_mode.h`), the buttons and scroll turns the menu hands the clip scene
///        (`MenuScene::hand_on`), and the exit (the pads are `pad_forward_spec.cpp`'s).
///
/// **Against a real `MenuScene` on the global guest's own stack**, because `activeNoteMode()` reads
/// exactly that: `shellHostUI`'s `SceneStack` for the menu's identity, then `menu_context().root`.
///
/// **The exit through a recording seam, and why.** The legacy handlers the exit calls dereference
/// `soundEditor.getCurrentMenuItem()` -- null under the guest -- on some of their paths; `setNoteModeLegacyCalls`
/// replaces each `instrumentClipView` call with a recorder, and the routing is pinned through it.
///
/// **Driven for real:** the clip scene's answer to a handed button on the paths that touch no navigation record --
/// AFFECT_ENTIRE in both modes and every swallowed button.
///
/// **Not covered here:** what the guest does with a handed event and an unhanded one --
/// `tests/unit/deluge/gui/shell_host_ui_buttons_spec.cpp`'s, against scenes that hand on whatever an example sets.

#include "gui/ui/shell_note_mode.h"

#include "base/notify/dirty_set.h"
#include "definitions_cxx.hpp"
#include "gui/ui/shell_host_ui.h" // shellHostUI
#include "gui/ui/ui.h"            // setRootUILowLevel, nullifyUIs, openUI, clearPendingUIRendering
#include "gui/views/session_root.h"
#include "hid/button.h"
#include "model/clip/instrument_clip.h"
#include "processing/sound/sound_drum.h"

#include "ui/scenes/instrument_clip/instrument_clip_scene.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/menu_scene.h"
#include "ui/scenes/menu/node_id.h"
#include "ui/scenes/menu/nodes/note.h"
#include "ui/scenes/overlay/param_popup_scene.h"
#include "ui/scenes/registry.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"
#include "ui/widgets/core/input.h"

#include "support/global_guest_menu.h"
#include "support/root_input.h"
#include "support/song_fixture.h"

#include <algorithm>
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
using deluge::ui::widgets::core::EncoderRole;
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
	EditorEditPad,
	RowPad,
	ExitEditor,
	ExitRow,
	Count,
};

/// @brief Every call the recorders saw.
struct Recorder {
	std::array<int, static_cast<size_t>(Call::Count)> counts{};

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

const guest::NoteModeLegacyCalls kRecording{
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

/// @brief The buttons the menu's own chain takes first in either note mode: Select, Back, Save, Learn, the views,
///        the column focus (Synth, Kit, Midi, CV), Play, Shift and the gold-knob pushes.
constexpr std::array kMenuKeeps{
    button::SELECT_ENC,   button::BACK,  button::SAVE,          button::LEARN,         button::KEYBOARD,
    button::SESSION_VIEW, button::SYNTH, button::KIT,           button::MIDI,          button::CV,
    button::PLAY,         button::SHIFT, button::MOD_ENCODER_0, button::MOD_ENCODER_1,
};

deluge::ui::shell::Scene* clip_scene() {
	return &instrument_clip::instrument_clip_scene();
}

/// @brief The scene the menu hands @p event on to over the guest's root, if any.
deluge::ui::shell::Scene* handed_to(const deluge::ui::shell::UiEvent& event) {
	return menu_scene().hand_on(event, shellHostUI.shell().stack().root());
}

/// @brief The scene the menu hands a press (@p on) or release of @p b on to, mapped as the guest maps it.
deluge::ui::shell::Scene* button_handed_to(deluge::hid::Button b, bool on) {
	const Cartesian xy = button::toXY(b);
	const deluge::ui::shell::BoardProfile& p = shellHostUI.shell().lowering().profile();
	const auto i = (static_cast<size_t>(xy.y) * p.button_cols) + static_cast<size_t>(xy.x);
	return handed_to(
	    {.kind = deluge::ui::shell::UiEvent::Kind::Button,
		 .on = on,
		 .button = i < p.button_by_matrix.size() ? p.button_by_matrix[i] : deluge::ui::shell::ButtonId::None});
}

/// @brief The scene the menu hands a turn of @p role by @p delta on to.
deluge::ui::shell::Scene* turn_handed_to(EncoderRole role, int8_t delta) {
	return handed_to({.kind = deluge::ui::shell::UiEvent::Kind::Encoder, .encoder = role, .delta = delta});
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

describe note_mode_buttons("MenuScene::hand_on -- the buttons the note editors leave the clip they edit", $ {
	it("hands no button on outside the note modes", _ {
		GlobalGuestGuard guest_guard;
		deluge::ui::scenes::spec::SongFixture fx = deluge::ui::scenes::spec::make_synth_song();
		expect(open_menu_on_global_guest_at(fx, Root::Sound)).to_be_true();

		for (deluge::hid::Button b : kAllButtons) {
			expect(button_handed_to(b, true)).to_be_null();
		}
	});

	it("keeps in either mode the buttons its own chain takes first: Select, Back, Save, Learn, the views, the column "
	   "focus, Play, Shift and the gold-knob pushes", _ {
		GlobalGuestGuard guest_guard;
		deluge::ui::scenes::spec::SongFixture fx = deluge::ui::scenes::spec::make_synth_song();
		for (Root root : {Root::NoteEditor, Root::NoteRowEditor}) {
			GlobalGuestGuard::empty_guest_stack();
			expect(open_menu_on_global_guest_at(fx, root)).to_be_true();
			for (deluge::hid::Button b : kMenuKeeps) {
				expect(button_handed_to(b, true)).to_be_null();
				expect(button_handed_to(b, false)).to_be_null();
			}
		}
	});

	it("hands every other button, press and release, to the clip scene in either mode", _ {
		GlobalGuestGuard guest_guard;
		deluge::ui::scenes::spec::SongFixture fx = deluge::ui::scenes::spec::make_synth_song();
		for (Root root : {Root::NoteEditor, Root::NoteRowEditor}) {
			GlobalGuestGuard::empty_guest_stack();
			expect(open_menu_on_global_guest_at(fx, root)).to_be_true();
			for (deluge::hid::Button b : kAllButtons) {
				if (std::ranges::find(kMenuKeeps, b) != kMenuKeeps.end()) {
					continue;
				}
				expect(button_handed_to(b, true)).to_equal(clip_scene());
				expect(button_handed_to(b, false)).to_equal(clip_scene());
			}
		}
	});

	it("the clip scene swallows AFFECT_ENTIRE on a kit: DEALT_WITH, affectEntire untouched", _ {
		// `handleNoteEditorButtonAction` names no AFFECT_ENTIRE arm and falls to
		// its final swallow.
		GlobalGuestGuard guest_guard;
		deluge::ui::scenes::spec::SongFixture fx = deluge::ui::scenes::spec::make_kit_song();
		(void)deluge::ui::scenes::spec::add_drum<SoundDrum>(fx);
		fx.clip->affectEntire = false;
		root_input::open(); // the scene holds the clip the handlers act on
		expect(open_menu_on_global_guest_at(fx, Root::NoteEditor)).to_be_true();

		const ActionResult result = shellHostUI.buttonAction(button::AFFECT_ENTIRE, true);
		root_input::tick();
		expect(result).to_equal(ActionResult::DEALT_WITH);
		expect(fx.clip->affectEntire).to_be_false();
	});

	it("the clip scene, under the note-row editor, toggles a kit clip's affectEntire on the press, not the release", _ {
		// `handleNoteRowEditorButtonAction`: `if (on && b == AFFECT_ENTIRE)`, then `if (KIT) { affectEntire = !affectEntire;
		// deluge::ports::focus_knobs_on(clip); }`, and `DEALT_WITH`.
		GlobalGuestGuard guest_guard;
		deluge::ui::scenes::spec::SongFixture fx = deluge::ui::scenes::spec::make_kit_song();
		(void)deluge::ui::scenes::spec::add_drum<SoundDrum>(fx);
		fx.clip->affectEntire = false;
		root_input::open(); // the scene holds the clip the handlers act on
		expect(open_menu_on_global_guest_at(fx, Root::NoteRowEditor)).to_be_true();

		ActionResult result = shellHostUI.buttonAction(button::AFFECT_ENTIRE, true);
		root_input::tick();
		expect(result).to_equal(ActionResult::DEALT_WITH);
		expect(fx.clip->affectEntire).to_be_true();

		result = shellHostUI.buttonAction(button::AFFECT_ENTIRE, false);
		root_input::tick();
		expect(result).to_equal(ActionResult::DEALT_WITH);
		expect(fx.clip->affectEntire).to_be_true();

		result = shellHostUI.buttonAction(button::AFFECT_ENTIRE, true);
		root_input::tick();
		expect(result).to_equal(ActionResult::DEALT_WITH);
		expect(fx.clip->affectEntire).to_be_false();
	});

	it("the clip scene, under the note-row editor, leaves a synth clip's affectEntire alone", _ {
		// Control for the example above, varying the output type: the `KIT` test.
		GlobalGuestGuard guest_guard;
		deluge::ui::scenes::spec::SongFixture fx = deluge::ui::scenes::spec::make_synth_song();
		fx.clip->affectEntire = false;
		root_input::open(); // the scene holds the clip the handlers act on
		expect(open_menu_on_global_guest_at(fx, Root::NoteRowEditor)).to_be_true();

		const ActionResult result = shellHostUI.buttonAction(button::AFFECT_ENTIRE, true);
		root_input::tick();
		expect(result).to_equal(ActionResult::DEALT_WITH);
		expect(fx.clip->affectEntire).to_be_false();
	});

	it("the clip scene takes any other handed button in both modes: DEALT_WITH", _ {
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
				const ActionResult result = shellHostUI.buttonAction(b, true);
				root_input::tick();
				root_input::tick();
				expect(result).to_equal(ActionResult::DEALT_WITH);
			}
		}
	});

	it("through the guest's own hook: AFFECT_ENTIRE in the note-row editor on a kit is the clip scene's", _ {
		// End to end in the one binary where every half is real: `ShellHostUI::buttonAction` -> `Shell::route_handed`
		// -> `MenuScene::hand_on` -> the clip scene.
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

describe note_mode_encoders("MenuScene::hand_on -- the scroll turns the note editors leave the clip they edit", $ {
	it("hands neither turn on outside the note modes", _ {
		GlobalGuestGuard guest_guard;
		deluge::ui::scenes::spec::SongFixture fx = deluge::ui::scenes::spec::make_synth_song();
		expect(open_menu_on_global_guest_at(fx, Root::Sound)).to_be_true();

		expect(turn_handed_to(EncoderRole::Horizontal, 1)).to_be_null();
		expect(turn_handed_to(EncoderRole::Vertical, -1)).to_be_null();
	});

	it("hands both turns to the clip scene in either mode, and no other encoder", _ {
		GlobalGuestGuard guest_guard;
		deluge::ui::scenes::spec::SongFixture fx = deluge::ui::scenes::spec::make_synth_song();
		for (Root root : {Root::NoteEditor, Root::NoteRowEditor}) {
			GlobalGuestGuard::empty_guest_stack();
			expect(open_menu_on_global_guest_at(fx, root)).to_be_true();
			expect(turn_handed_to(EncoderRole::Horizontal, -3)).to_equal(clip_scene());
			expect(turn_handed_to(EncoderRole::Vertical, 2)).to_equal(clip_scene());
			expect(turn_handed_to(EncoderRole::Select, 1)).to_be_null();
			expect(turn_handed_to(EncoderRole::GoldUpper, 1)).to_be_null();
		}
	});

	it("through the guest's own hooks: a handed turn is dealt with", _ {
		GlobalGuestGuard guest_guard;
		deluge::ui::scenes::spec::SongFixture fx = deluge::ui::scenes::spec::make_synth_song();
		root_input::open(); // the scene holds the clip it scrolls
		for (Root root : {Root::NoteEditor, Root::NoteRowEditor}) {
			GlobalGuestGuard::empty_guest_stack();
			expect(open_menu_on_global_guest_at(fx, root)).to_be_true();
			expect(shellHostUI.horizontalEncoderAction(-1)).to_equal(ActionResult::DEALT_WITH);
			expect(shellHostUI.verticalEncoderAction(1)).to_equal(ActionResult::DEALT_WITH);
			root_input::tick();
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
