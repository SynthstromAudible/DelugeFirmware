/// @file
/// @brief The note editor's and note-row editor's input through the guest: which of `SoundEditor`'s note modes is on
///        (`ports::note_edit::note_editor_open` and `note_row_editor_open`), the buttons and scroll turns the menu
///        hands the clip scene
///        (`MenuScene::hand_on`), and the exit as the menu leaves the stack (the pads are `pad_forward_spec.cpp`'s).
///
/// **Against a real `MenuScene` on the global guest's own stack**, because the note modes are the surface the menu lays
/// over the root while it is stacked at a note root.
///
/// **Driven for real:** the clip scene's answer to a handed button on the paths that touch no navigation record --
/// AFFECT_ENTIRE in both modes and every swallowed button.
///
/// **Not covered here:** what the guest does with a handed event and an unhanded one --
/// `tests/unit/deluge/gui/shell_host_ui_buttons_spec.cpp`'s, against scenes that hand on whatever an example sets.

#include "ports/note_edit_seam.h"

#include "gui/ui/shell_guest_note_session.h" // shared_note_edit_session
#include "ui/scenes/services/note_edit_session.h"

#include "base/notify/dirty_set.h"
#include "definitions_cxx.hpp"
#include "gui/ui/shell_host_ui.h" // shellHostUI
#include "hid/button.h"
#include "model/clip/instrument_clip.h"
#include "processing/sound/sound_drum.h"

#include "ui/scenes/instrument_clip/instrument_clip_scene.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/menu_scene.h"
#include "ui/scenes/menu/node_id.h"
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
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

// `gui/ui/ui.cpp`: the pending-grid-render accumulators `uiNeedsRendering` writes, which
// `ui.h` does not export, declared here.
extern uint32_t whichMainRowsNeedRendering;
extern uint32_t whichSideRowsNeedRendering;

using namespace deluge::ui::scenes;
using deluge::ui::scenes::menu::MenuContext;
using deluge::ui::scenes::menu::Node;
using deluge::ui::shell::SceneId;
using deluge::ui::shell::SceneKind;
using deluge::ui::widgets::core::EncoderRole;
namespace nodes = deluge::ui::scenes::menu::nodes;
namespace button = deluge::hid::button;
namespace guest = deluge::gui::ui;
using deluge::ui::scenes::services::EditPress;
namespace root_input = deluge::ui::test::root_input;
using deluge::ui::scenes::spec::GlobalGuestGuard;
using deluge::ui::scenes::spec::menu_context_at;
using deluge::ui::scenes::spec::open_menu_on_global_guest_at;
using deluge::ui::scenes::spec::UiStackGuard;

namespace {

/// @brief Which of the menu's note modes owns note edits, as `inNoteEditor()` / `inNoteRowEditor()` answer.
enum class MenuNoteMode : uint8_t { None, NoteEditor, NoteRowEditor };

/// @return The note mode the note-edit owner says is on.
MenuNoteMode note_mode() {
	return deluge::ports::note_edit::note_editor_open()       ? MenuNoteMode::NoteEditor
	       : deluge::ports::note_edit::note_row_editor_open() ? MenuNoteMode::NoteRowEditor
	                                                          : MenuNoteMode::None;
}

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
describe note_mode_active("the note modes -- inNoteEditor() / inNoteRowEditor(), for input", $ {
	it("answers the menu's root while the menu is on the guest's stack", _ {
		GlobalGuestGuard guest_guard;
		deluge::ui::scenes::spec::SongFixture fx = deluge::ui::scenes::spec::make_synth_song();

		expect(open_menu_on_global_guest_at(fx, Root::NoteEditor)).to_be_true();
		expect(note_mode()).to_equal(MenuNoteMode::NoteEditor);

		GlobalGuestGuard::empty_guest_stack();
		expect(open_menu_on_global_guest_at(fx, Root::NoteRowEditor)).to_be_true();
		expect(note_mode()).to_equal(MenuNoteMode::NoteRowEditor);
	});

	it("answers None for every other root on the guest's stack", _ {
		GlobalGuestGuard guest_guard;
		deluge::ui::scenes::spec::SongFixture fx = deluge::ui::scenes::spec::make_synth_song();
		for (Root root : kOtherRoots) {
			GlobalGuestGuard::empty_guest_stack();
			expect(open_menu_on_global_guest_at(fx, root)).to_be_true();
			expect(menu_scene().menu_context().root).to_equal(root);
			expect(note_mode()).to_equal(MenuNoteMode::None);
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
		expect(note_mode()).to_equal(MenuNoteMode::None);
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
		expect(note_mode()).to_equal(MenuNoteMode::NoteEditor);

		// The mod-encoder value popup, named by its own registration constant
		// (`overlay::kParamPopupSceneKind`) and asserted to BE that scene once pushed, so
		// a registry reorder cannot silently retarget this half at another kind. It is
		// input-transparent (`ParamPopupScene::input_transparent`).
		expect(shellHostUI.shell().stack().push(SceneId{overlay::kParamPopupSceneKind, 0})).to_be_true();
		expect(&shellHostUI.shell().stack().top())
		    .to_equal(static_cast<deluge::ui::shell::Scene*>(&overlay::param_popup_scene()));
		expect(note_mode()).to_equal(MenuNoteMode::NoteEditor);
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
		expect(note_mode()).to_equal(MenuNoteMode::None);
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

describe note_mode_exit("MenuScene::on_exit -- SoundEditor::exitCompletely's note arms", $ {
	// `SoundEditor::exitCompletely` (`origin/main:src/deluge/gui/ui/sound_editor.cpp`) runs
	// `instrumentClipView.exitNoteEditor()` or `exitNoteRowEditor()` before its `close()`: here, the menu's own as it
	// leaves the stack, whichever path removes it.
	const auto remembered = [] { return guest::shared_note_edit_session().remembered().size(); };
	const auto remember_one = [] {
		(void)guest::shared_note_edit_session().remember(EditPress{.x = 3, .y = 1, .pos = 48});
	};

	it("forgets the note editor's remembered notes as the menu leaves the stack", _ {
		GlobalGuestGuard guest_guard;
		deluge::ui::scenes::spec::SongFixture fx = deluge::ui::scenes::spec::make_synth_song();
		root_input::open(); // the clip root's scene, whose remembered notes they are
		expect(open_menu_on_global_guest_at(fx, Root::NoteEditor)).to_be_true();
		remember_one();
		expect(remembered()).to_equal(size_t{1});

		expect(shellHostUI.shell().stack().remove(SceneKind::FirstApp)).to_be_true();
		expect(remembered()).to_equal(size_t{0});
	});

	it("keeps them as the note-row editor or any other root's menu leaves", _ {
		GlobalGuestGuard guest_guard;
		deluge::ui::scenes::spec::SongFixture fx = deluge::ui::scenes::spec::make_synth_song();
		root_input::open();
		std::vector<Root> roots{kOtherRoots.begin(), kOtherRoots.end()};
		roots.push_back(Root::NoteRowEditor);
		for (Root root : roots) {
			GlobalGuestGuard::empty_guest_stack();
			guest::shared_note_edit_session().forget_remembered();
			expect(open_menu_on_global_guest_at(fx, root)).to_be_true();
			remember_one();
			expect(shellHostUI.shell().stack().remove(SceneKind::FirstApp)).to_be_true();
			expect(remembered()).to_equal(size_t{1});
		}
		guest::shared_note_edit_session().forget_remembered();
	});

	it("keeps them as the menu replaces itself (a re-root or a retarget in place)", _ {
		GlobalGuestGuard guest_guard;
		deluge::ui::scenes::spec::SongFixture fx = deluge::ui::scenes::spec::make_synth_song();
		root_input::open();
		expect(open_menu_on_global_guest_at(fx, Root::NoteEditor)).to_be_true();
		remember_one();
		const SceneId at{SceneKind::FirstApp,
		                 deluge::ui::scenes::menu::node_id(deluge::ui::scenes::spec::menu_node_for_root(Root::NoteEditor))};
		expect(shellHostUI.shell().stack().replace_top(at)).to_be_true();
		expect(remembered()).to_equal(size_t{1});
		expect(deluge::ports::note_edit::note_editor_open()).to_be_true();
		expect(shellHostUI.shell().stack().remove(SceneKind::FirstApp)).to_be_true();
		expect(remembered()).to_equal(size_t{0});
	});

	it("keeps them while the menu stays on the stack", _ {
		GlobalGuestGuard guest_guard;
		deluge::ui::scenes::spec::SongFixture fx = deluge::ui::scenes::spec::make_synth_song();
		root_input::open();
		expect(open_menu_on_global_guest_at(fx, Root::NoteEditor)).to_be_true();
		remember_one();
		shellHostUI.shell().tick(1);
		expect(remembered()).to_equal(size_t{1});
		expect(shellHostUI.shell().stack().remove(SceneKind::FirstApp)).to_be_true();
	});
});
// clang-format on

DELUGE_SPEC(note_mode_spec, note_mode_active, note_mode_buttons, note_mode_encoders, note_mode_exit)
