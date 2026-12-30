/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#include "util/menu_entry.h"
#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "gui/l10n/strings.h"
#include "ports/knob_focus.h"
#include "ui/scenes/root_kinds.h"

#include "app/guest.h"
#include "app/hosts.h"
#include "app/ui_host.h"
#include "gui/ui/legacy_ui_modes.h"
#include "gui/ui/menu_view_of.h"
#include "gui/ui/shell_drum_creator.h"
#include "gui/ui/shell_pad_forward.h"
#include "gui/ui/string_notice.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/output.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "ports/automation_view.h"
#include "ports/browser_host.h" // publishMenuTarget
#include "ports/host_ports.h"
#include "ports/instrument_clip_view.h"
#include "ports/note_edit_seam.h"
#include "ports/session_root.h"
#include "ports/view.h"
#include "ui/scenes/menu/chains.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/menu_scene.h"
#include "ui/scenes/menu/menu_state.h"
#include "ui/scenes/menu/node_id.h"
#include "ui/scenes/menu/nodes/dx.h"
#include "ui/scenes/menu/nodes/dx_tables.h"
#include "ui/scenes/menu/nodes/sound_actions.h"
#include "ui/scenes/menu/nodes/sound_osc.h"
#include "ui/scenes/menu/shortcuts.h"
#include "ui/scenes/registry.h"
#include "ui/scenes/services/menu_entry.h"
#include "ui/shell/gesture.h"
#include "ui/shell/scene.h"
#include "util/notify.h"
#include "util/sound_menu_open.h"

import std.compat;

import deluge.ui.gfx.color;
import deluge.ui.gfx.palette;

using deluge::ui::gfx::Color;

/// @file
/// @brief The fourteen sites that open the menu, and what each one wanted open.
///
/// The fourteen are not uniform, and a reader deciding whether to add a fifteenth needs to know
/// which shape it is. Each one opens the menu through this file.
///
// clang-format off
/// | # | site | what node it wants, and how it says so today | mapped to |
/// |---|---|---|---|
/// | 1 | `origin/main:src/deluge/gui/views/view.cpp` `View::buttonAction` | `soundEditor.setup()` with SHIFT held, so `setup()`'s three view tests (in `SoundEditor::setup`) are all false and the root is `settingsRootMenu` | `MenuContext::Root::Settings`, i.e. all four UI arguments false. The same reading, for the same arm, that `services::GlobalControls::handle_settings_menu` already made (`services::GlobalControls::handle_settings_menu`) |
/// | 2 | `origin/main:src/deluge/gui/views/session_view.cpp` `SessionView::buttonAction` | `soundEditor.setup()` with no shift from the session view -> `soundEditorRootMenuSongView` (`SoundEditor::setup`) | `Root::Song`; `sessionViewRoot` true, which is the *only* thing two items in that root read (`MenuContext::is_session_view`) |
/// | 3 | `origin/main:src/deluge/gui/views/arranger_view.cpp` `ArrangerView::buttonAction` | the same call from the arranger -> the same `soundEditorRootMenuSongView` | `Root::Song`, `sessionViewRoot` **false** |
/// | 4 | `origin/main:src/deluge/gui/views/performance_view.cpp` `PerformanceView::buttonAction` | `soundEditor.setup(nullptr, &soundEditorRootMenuPerformanceView)` -- an explicitly named root | `Root::Performance`, which `context_for` picks from `performance_view`. Named by fact rather than by pointer, and they agree because this arm is `SELECT_ENC && !shift` inside `PerformanceView` |
/// | 5 | `origin/main:src/deluge/gui/views/audio_clip_view.cpp` `AudioClipView::buttonAction` | `soundEditor.setup(getCurrentClip())` on an `AudioClip` -> `soundEditorRootMenuAudioClip` (`SoundEditor::setup` in `origin/main:src/deluge/gui/ui/sound_editor.cpp`) | `Root::AudioClip` (`context_for`) |
/// | 6 | `origin/main:src/deluge/model/clip/instrument_clip_minder.cpp` `InstrumentClipMinder::buttonAction` | `setupKitGlobalFXMenu` from `KIT && affectEntire`, then `soundEditor.setup(getCurrentClip())` -- the root is then one of six, chosen by output type, affect-entire and the selected drum's type (`SoundEditor::setup` in `origin/main:src/deluge/gui/ui/sound_editor.cpp`) | whichever of `MidiOrCv` / `KitGlobalFx` / `MidiDrum` / `GateDrum` / `Drum` / `Sound` `context_for` picks -- the same six tests in the same order |
/// | 7 | `origin/main:src/deluge/gui/views/automation_view.cpp` `handleSelectEncoderButtonAction` | `setup(clip)` as site 6, except the clip is `nullptr` on the arranger (so: the song root), and the arm also runs under `UI_MODE_NOTES_PRESSED` with pad selection on, where `setup()` infers `noteEditorRootMenu` for an instrument clip | the same six, `Root::Song` when `onArrangerView`, and `Root::NoteEditor` through `NoteMode::NoteEditorFromUiMode` under `UI_MODE_NOTES_PRESSED` on an instrument clip |
/// | 8 | `origin/main:src/deluge/gui/views/instrument_clip_view.cpp` `InstrumentClipView::buttonAction` | `soundEditor.setup(getCurrentInstrumentClip(), &menu_item::file0SelectorMenu, 0)` -- a named *leaf*, not a root | `Root::Sound` plus `SceneId::arg = node_id(nodes::file0_selector)`, the ported `file0SelectorMenu`. The one site that exercises a non-zero `arg` |
/// | 12 | `origin/main:src/deluge/gui/views/instrument_clip_view.cpp` `InstrumentClipView::enterNoteEditor` | `soundEditor.setup(clip, &noteEditorRootMenu)` -- an explicitly named root, the one `setup()` would itself pick under `UI_MODE_NOTES_PRESSED` (`SoundEditor::setup` in `origin/main:src/deluge/gui/ui/sound_editor.cpp`) | `Root::NoteEditor`. `context_for` never assigns it, because `src/ui/scenes` may not read `currentUIMode`; the gate passes `NoteMode::NoteEditor` instead, and `openMenu` overrides the resolved root with it |
/// | 13 | `origin/main:src/deluge/gui/views/instrument_clip_view.cpp` `InstrumentClipView::enterNoteRowEditor` | `soundEditor.setup(clip, &noteRowEditorRootMenu)` -- the same, under `UI_MODE_AUDITIONING` (`origin/main:src/deluge/gui/ui/sound_editor.cpp`) | `Root::NoteRowEditor` through `NoteMode::NoteRowEditor`. Inside the menu the same shortcut re-roots the open menu (`openShellNoteRowEditor`); `main` stacks a second editor there and BACK then sticks, which is accepted as `main`'s bug |
/// | 9 | `util/sound_menu_open.h` `menuShortcutPadAction`, from a clip view, the keyboard screen or the performance view | `setup(currentClip, item, x & 1)` on the item legacy's shortcut tables name for the pad, behind the Shift/audition gate, the coming-soon popup and the sequence-direction arm | `menuShortcutPadAction`, the whole press: with the guest closed the kit-global-FX latch first (`menuKitGlobalFx`), as legacy's first statement writes `setupKitGlobalFXMenu`; then the gate (`shortcutPadGate`), the coming-soon popup (`menu::shortcut_coming_soon`), the sequence-direction arm, then `openMenuAtShortcut` on the node `menu::shortcut_node` names, landed where `setup()` lands it (`MenuScene::arm_shortcut_landing`); off a clip minder, the song view's table and the song, as legacy's call reads them. A node that does not apply says "PARAMETER NOT APPLICABLE"; the DX7 fallback, `modulator0Volume` refused on a DX7 source, opens `nodes::dx_param` alone on the param it showed last (`nodes::dx_shortcut_fallback`; legacy tests the source the previous menu left). With the guest open, a pad the Settings root forwards re-roots it in place. |
/// | 11 | `origin/main:src/deluge/model/clip/instrument_clip_minder.cpp` `InstrumentClipMinder::createNewInstrument` | `soundEditor.setup(clip, &dxMenu, 0)` on a new FM synth -- a named submenu (`origin/main:src/deluge/gui/ui/menus.cpp`) | `MenuNode::Dx`, `SceneId::arg = node_id(nodes::dx_menu)`; a named node, so no undo-log wipe |
/// | 15 | `origin/main:src/deluge/gui/ui/keyboard/column_controls/dx.cpp` `DXColumn::handlePad`, Shift + a DX column pad on the keyboard screen | `dxParam.openForOpOrGlobal(op)` (`origin/main:src/deluge/gui/menu_item/dx/param.cpp`): `setup(getCurrentClip(), &dxParam, 0)` when the editor is not already on the page, then the operator's param -- or, on the page, the toggle and carry | `openShellDxColumn`: with the guest closed `MenuNode::DxParam` on `dx::column_param`'s param, its pad blinking, no undo-log wipe; with it open `MenuScene::dx_column_press`, which toggles on the page or re-targets the menu to it with a `Replace` |
/// | 14 | `deluge/ports/drum_creator.cpp` `enter_drum_creator` (`main`'s `InstrumentClipView::enterDrumCreator`) | `soundEditor.setup(clip, &file0SelectorMenu, 0)`, then `openUI(&audioRecorder)` for a take or `openUI(&sampleBrowser)`; if that refuses, `openUI(&soundEditor)`, whose `FileSelector::beginSession` opens the browser again | (a) RECORD (adding a drum row, or with an audition pad held): `openShellDrumRecorder` opens the guest on `nodes::sample0_recorder`, whose hook pushes the recorder scene; it leaves the menu at the take's end, as legacy's recorder leaves the clip view. A refused take lands on `nodes::file0_selector` instead (`landMenuOnFileSelectorIfRecorderRefuses`), whose hook pushes the browser scene, as legacy's fallback does. (b) Otherwise `openShellDrumCreator` opens the guest on `nodes::file0_selector`, whose hook pushes the browser scene on the new drum. A guest that refuses to open says setup()'s refusal (`Error::UNSPECIFIED`) and nothing legacy opens |
///
// clang-format on
///

namespace deluge::gui::ui {
namespace {

namespace menu = deluge::ui::scenes::menu;
namespace services = deluge::ui::scenes::services;

/// @brief Resolve @p node to the stable node id `SceneId::arg` carries, or 0 for the context root.
///
/// @return `false` when a named node has no id, which means `ui::scenes::assigned_node_ids()` never
///         ran over a tree containing it. Refusing is deliberate: id 0 means "the context's root"
///         to `MenuScene::on_enter` (`ui/scenes/menu/menu_scene.cpp`), so a silently-zero id
///         would open the wrong menu rather than none.
bool resolveNodeId(MenuNode node, uint16_t& out) {
	switch (node) {
	case MenuNode::ContextRoot:
		out = 0;
		return true;
	case MenuNode::Osc0FileSelector:
		out = menu::node_id(menu::nodes::file0_selector);
		return out != 0;
	case MenuNode::Osc0Recorder:
		out = menu::node_id(menu::nodes::sample0_recorder);
		return out != 0;
	case MenuNode::Dx:
		out = menu::node_id(menu::nodes::dx_menu);
		return out != 0;
	case MenuNode::DxParam:
		out = menu::node_id(menu::nodes::dx_param);
		return out != 0;
	}
	return false;
}

/// @brief The menu entry the menu scene owns: the kit global-FX latch and the open plan.
services::MenuEntry& entry() {
	return deluge::ui::scenes::menu_scene().entry();
}

/// @brief The host's node as the service's, value for value.
services::OpenNode openNodeOf(MenuNode node) {
	switch (node) {
	case MenuNode::ContextRoot:
		return services::OpenNode::ContextRoot;
	case MenuNode::Osc0FileSelector:
		return services::OpenNode::Osc0FileSelector;
	case MenuNode::Osc0Recorder:
		return services::OpenNode::Osc0Recorder;
	case MenuNode::Dx:
		return services::OpenNode::Dx;
	case MenuNode::DxParam:
		return services::OpenNode::DxParam;
	}
	return services::OpenNode::ContextRoot;
}

/// @brief The host's note mode as the service's, value for value.
services::NoteOpen noteOpenOf(NoteMode mode) {
	switch (mode) {
	case NoteMode::None:
		return services::NoteOpen::None;
	case NoteMode::NoteEditor:
		return services::NoteOpen::NoteEditor;
	case NoteMode::NoteRowEditor:
		return services::NoteOpen::NoteRowEditor;
	case NoteMode::NoteEditorFromUiMode:
		return services::NoteOpen::NoteEditorFromUiMode;
	}
	return services::NoteOpen::None;
}

/// @brief `menu::context_for` plus the two facts about the root UI that `src/ui/scenes` may not read.
menu::MenuContext resolveContext(Clip* clip, int32_t sourceIndex, bool performanceView, bool sessionOrArrangerRoot,
                                 bool sessionViewRoot, bool kitGlobalFx) {
	// The menu opens in the song the app plays, which the app's ports act on.
	menu::MenuContext ctx = menu::context_for(currentSong->project, &deluge::ports::host_ports(),
	                                          deluge::gui::menuViewOf(clip), static_cast<int8_t>(sourceIndex),
	                                          performanceView, sessionOrArrangerRoot, sessionViewRoot, kitGlobalFx);
	ctx.root_greyout = deluge::gui::menuRootGreyout();
	ctx.root_view = deluge::gui::menuRootView();
	return ctx;
}

/// @brief Both note entries' kit `affectEntire` clear, once the context resolved and before the menu opens: the clip
///        and the context both say off afterwards.
///
/// The kit `affectEntire` clear both note entries do once `soundEditor.setup` has succeeded and
/// before `openUI` -- `InstrumentClipView::enterNoteEditor` and `enterNoteRowEditor`, the same
/// three statements in both. `ctx.affect_entire` is `ctx.is_kit && affectEntire` (`context_for`),
/// so testing it alone is legacy's nested `if (KIT) { if (affectEntire) {` collapsed to one test.
void clearKitAffectEntireForNoteMode(menu::MenuContext& ctx, Clip* clip) {
	if (!ctx.affect_entire) {
		return;
	}
	static_cast<InstrumentClip*>(clip)->affectEntire = false;
	// `ctx.affect_entire` is a snapshot taken by `context_for` above,
	// and nothing re-resolves it after this clear -- but `sequence::Direction::getIndividualNoteRow`
	// reads `clip->affectEntire` LIVE (`origin/main:src/deluge/gui/menu_item/sequence/direction.h`), after legacy's own
	// identical clear. So the installed context must agree with the clip it just edited, or
	// the play-direction binding's `!ctx.affect_entire && ctx.is_kit` test
	// (`ui/scenes/menu/bindings.cpp`) would still read `true` and the note-row editor would keep
	// editing the kit's own `sequenceDirectionMode` instead of the selected drum's row.
	ctx.affect_entire = false;
	deluge::ports::focus_knobs_on(clip);
}

/// @brief `editKitAffectEntire` for a given clip: a kit clip with affect-entire on.
bool kitAffectEntireNow(const Clip* clip) {
	return clip != nullptr && clip->type == ClipType::INSTRUMENT && clip->output->type == OutputType::KIT
	       && static_cast<const InstrumentClip*>(clip)->affectEntire;
}

/// @brief The root node @p ctx opens on (`MenuScene::root_for`), or `nullptr` when there is none.
///
/// A refusal, not decoration, though unreachable: `context_for` only ever assigns a real
/// enumerator, never `Root::Count`.
const menu::Node* rootNodeFor(const menu::MenuContext& ctx) {
	return menu::MenuScene::root_for(ctx);
}

/// @brief Install @p ctx on `MenuScene` and open the guest on @p arg, on where @p shortcut lands when it is given, or
///        else on @p root's page with @p pageColumn focused when that is; the same with the guest already open.
///
/// The root passed to `open` is not what decides where the menu lands -- `MenuScene::on_enter`
/// re-roots from `SceneId::arg`, or from `ctx_.root` for `arg == 0` (the `@warning` on
/// `MenuScene::open`). It is spelled with the resolved root because `open(root, ctx)` is the only
/// entry point that installs a `MenuContext`.
///
/// With the guest already open the open menu re-roots in place instead, as legacy's `setup()` re-sets the open editor.
/// The guest is taken to be the frontmost UI there: the legacy context menus and the scenes' context menus take every
/// pad, so no press arrives while another UI is pushed above it.
/// @return Whether the guest is now open.
bool openMenuGuest(const menu::Node& root, const menu::MenuContext& ctx, uint16_t arg, const menu::Node* shortcut,
                   const menu::Node* pageColumn = nullptr) {
	if (deluge::app::guest().is_open()) {
		// `setup()` on the open editor, then `enterOrUpdateSoundEditor`'s already-open arm, `beginScreen`: the open
		// menu re-roots in place. A Shift + pad the Settings root forwards to the keyboard screen or the performance
		// view arrives here; `openUI` would push the guest over itself.
		// As the closed arm below: a shortcut's landing wins over a page column.
		if (shortcut == nullptr && pageColumn != nullptr) {
			deluge::ui::scenes::menu_scene().reroot(root, ctx, *pageColumn);
		}
		else {
			deluge::ui::scenes::menu_scene().reroot_at(root, ctx, arg, shortcut);
		}
		deluge::app::guest().refresh_root_facts();
		deluge::base::notify::notice_cancel_popup();
		return true;
	}
	// A guest torn down without its close (`deluge::app::take_down_uis`) leaves the creator's drum behind; a new guest
	// is not its.
	forgetShellDrumCreator();
	deluge::ui::scenes::menu_scene().open(root, ctx);
	if (shortcut != nullptr) {
		arg = deluge::ui::scenes::menu_scene().arm_shortcut_landing(*shortcut);
	}
	else if (pageColumn != nullptr) {
		arg = deluge::ui::scenes::menu_scene().arm_page_landing(root, *pageColumn);
	}
	deluge::app::guest().set_initial_scene(
	    deluge::ui::shell::SceneId{.kind = deluge::ui::shell::SceneKind::FirstApp, .arg = arg});
	// `setup()` cancels whatever popup legacy's display holds once it has found its item: a drum name an audition
	// left up does not stay over the menu.
	deluge::base::notify::notice_cancel_popup();
	return deluge::app::open_guest();
}

/// @brief `MenuScene::KitGlobalShortcutFn`: while the latch is set, the kit's own effects resolved now, as legacy's
///        `setup()` resolves them from `setupKitGlobalFXMenu`; `nullopt` while it is clear.
std::optional<menu::MenuContext> kitGlobalShortcutContext(const menu::MenuContext& open) {
	if (!entry().kit_global_fx() || currentSong == nullptr) {
		return std::nullopt;
	}
	const bool clipMinder = deluge::ports::view::root().clip_minder;
	const menu::MenuContext kitGlobal =
	    resolveContext(clipMinder ? getCurrentClip() : nullptr, open.source_index,
		               deluge::ports::view::root_is(deluge::ui::scenes::root_kind::kPerformance), !clipMinder,
		               deluge::ports::view::root_is(deluge::ui::scenes::root_kind::kSession), /*kitGlobalFx=*/true);
	if (!kitGlobal.resolved || !kitGlobal.is_kit_global_fx) {
		return std::nullopt;
	}
	return kitGlobal;
}

} // namespace

bool menuKitGlobalFx() {
	return entry().kit_global_fx();
}

void clearMenuKitGlobalFx() {
	entry().clear_kit_global_fx();
}

void setMenuKitGlobalFx(bool latched) {
	entry().set_kit_global_fx(latched);
}

void latchMenuKitGlobalFxOnReentry() {
	entry().latch_on_reentry(currentSong != nullptr && kitAffectEntireNow(getCurrentClip()),
	                         deluge::ports::view::shift_held(),
	                         deluge::ports::view::held(deluge::ui::shell::Gesture::Auditioning));
}

namespace {

/// @brief How `SoundEditor::buttonAction`'s UI-mode gates answer the held gestures now: LEARN's press acts only with
///        nothing held, SELECT and BACK only with exactly one of five. The menu asks at each decision
///        (`MenuScene::set_host_mode_gates`).
menu::MenuScene::HostModeGates menuModeGates() {
	// A record count-in or a stem export held a mode of its own in `main`, which neither gate names.
	const bool engine = engine_mode_active();
	using deluge::ports::view::held_only;
	using deluge::ui::shell::Gesture;
	const bool none = deluge::ports::view::none_held();
	const bool selectAndBack = !engine
	                           && (none || held_only(Gesture::Auditioning) || held_only(Gesture::NotesHeld)
	                               || held_only(Gesture::AffectEntireHeld) || held_only(Gesture::Stuttering));
	return {.learn = !engine && none, .select_and_back = selectAndBack};
}

} // namespace

void wireShellKitGlobalShortcuts() {
	deluge::ui::scenes::menu_scene().set_kit_global_shortcut_source(&kitGlobalShortcutContext);
	deluge::ui::scenes::menu_scene().set_context_adopted_hook(&deluge::ports::publishMenuTarget);
	deluge::ui::scenes::menu_scene().set_reentry_hook(&latchMenuKitGlobalFxOnReentry);
	deluge::ui::scenes::menu_scene().set_host_mode_gates(&menuModeGates);
}

bool openMenu(Clip* clip, int32_t sourceIndex, bool performanceView, bool sessionOrArrangerRoot, bool sessionViewRoot,
              bool kitGlobalFx, MenuNode node, NoteMode noteMode) {
	// The site's own write comes before its `setup()`, and stays should `setup()` refuse. `setup()` then edits what
	// the latch says, which a pad pressed with affect-entire on may have left set after the button went off: the
	// kit's own effects under the root the clip's affect-entire picks.
	entry().latch_kit_global_fx(kitGlobalFx);
	if (currentSong == nullptr) {
		return false;
	}

	uint16_t arg = 0;
	if (!resolveNodeId(node, arg)) {
		return false;
	}

	menu::MenuContext ctx = resolveContext(clip, sourceIndex, performanceView, sessionOrArrangerRoot, sessionViewRoot,
	                                       entry().kit_global_fx());
	// The plan reads `ctx.affect_entire` as the clip stood before the clear below, exactly as legacy's own
	// `soundEditor.setup` call runs before its `if (clip->affectEntire)` clear. Its undo wipe is `SoundEditor::setup`'s
	// one side effect that is neither UI nor context, picked up here: without it a user could undo past a menu edit
	// where main stops them. Neither the remembered range nor the first range's allocation is done here: the source
	// keeps the range (`SourceResources::defaultRangeI`), and the allocation belongs to whoever opens a range-dependent
	// item, `MenuScene::on_enter`, which takes the node id through `SceneId::arg`.
	const services::OpenPlan plan =
	    entry().plan_open(ctx, {.node = openNodeOf(node), .note = noteOpenOf(noteMode), .has_clip = clip != nullptr});
	if (plan.refused) {
		return false;
	}
	ctx.root = plan.root;
	const menu::Node* root = rootNodeFor(ctx);
	if (root == nullptr) {
		return false;
	}
	if (plan.clear_kit_affect_entire) {
		clearKitAffectEntireForNoteMode(ctx, clip);
	}
	return openMenuGuest(*root, ctx, arg, nullptr);
}

bool openMenuAtShortcut(Clip* clip, int32_t x, int32_t y, bool performanceView, bool sessionOrArrangerRoot,
                        bool sessionViewRoot, bool kitGlobalFx) {
	entry().latch_kit_global_fx(kitGlobalFx);
	if (currentSong == nullptr) {
		return false;
	}
	// `potentialShortcutPadAction`'s `thingIndex = x & 1`: an odd column addresses source 1.
	const menu::MenuContext ctx =
	    resolveContext(clip, x & 1, performanceView, sessionOrArrangerRoot, sessionViewRoot, entry().kit_global_fx());
	if (!ctx.resolved) {
		return false;
	}
	// A pad with no node opens nothing and says nothing: legacy's item is null there.
	const menu::Node* node = menu::shortcut_node(ctx.root, menu::shortcuts_version(ctx), false, static_cast<uint8_t>(x),
	                                             static_cast<uint8_t>(y));
	const menu::Node* root = rootNodeFor(ctx);
	if (node == nullptr || menu::node_id(*node) == 0 || root == nullptr) {
		return false;
	}
	if (!menu::shortcut_applies(*node, ctx)) {
		// The DX7 fallback opens the parameter page alone, or lands on the DX7's column as the type's shortcut lands;
		// any other refusal is `setup()`'s, with its popup.
		const menu::Node* fallback = menu::nodes::dx_shortcut_fallback(*node, ctx, static_cast<uint8_t>(x));
		if (fallback == nullptr) {
			(void)deluge::base::notify::notice_popup(deluge::l10n::String::STRING_FOR_PARAMETER_NOT_APPLICABLE, 0,
			                                         false);
			return false;
		}
		return fallback == &menu::nodes::dx_param ? openMenuGuest(*root, ctx, menu::node_id(*fallback), nullptr)
		                                          : openMenuGuest(*root, ctx, 0, fallback);
	}
	// No undo-log wipe: `setup()` wipes only when it is given no item.
	return openMenuGuest(*root, ctx, 0, node);
}

bool editKitAffectEntire() {
	// Null when the current clip is an audio clip, which a claim reaches this with after loading a file.
	InstrumentClip* clip = getCurrentInstrumentClip();
	return getCurrentOutputType() == OutputType::KIT && clip != nullptr && clip->affectEntire;
}

void clipShortcutsOverviewColours(Color colours[kDisplayHeight][kDisplayWidth]) {
	const menu::MenuContext ctx =
	    resolveContext(getCurrentClip(), 0, /*performanceView=*/false,
		               /*sessionOrArrangerRoot=*/false, /*sessionViewRoot=*/false, editKitAffectEntire());
	const services::ShortcutOverview overview = services::shortcut_overview(ctx, entry().kit_global_fx());
	for (int32_t y = 0; y < kDisplayHeight; y++) {
		for (int32_t x = 0; x < kDisplayWidth; x++) {
			colours[y][x] = overview[y][x];
		}
	}
}

namespace {

/// @brief The host's gate as the service's, value for value.
services::ShortcutGate shortcutGateOf(ShortcutPadGate gate) {
	switch (gate) {
	case ShortcutPadGate::Forward:
		return services::ShortcutGate::Forward;
	case ShortcutPadGate::Swallow:
		return services::ShortcutGate::Swallow;
	case ShortcutPadGate::Shift:
		return services::ShortcutGate::Shift;
	case ShortcutPadGate::Audition:
		return services::ShortcutGate::Audition;
	}
	return services::ShortcutGate::Forward;
}

/// @brief Where a shortcut press opens the menu: the clip it edits (none off a clip minder, where main reads the song
///        view's table and `setup()` edits the song) and the root it opens from.
struct ShortcutOpen {
	Clip* clip = nullptr;
	bool clip_minder = false;
	bool performance_root = false;
	bool session_root = false;
};

/// @brief The facts past the gate, for a press the gate takes: the clip, the context and the pad's shortcut.
/// @param open Filled with where the press opens the menu.
void shortcutFactsPastGate(services::ShortcutPressFacts& facts, ShortcutOpen& open) {
	Clip* const clip = getCurrentClip();
	facts.has_clip = clip != nullptr;
	if (clip == nullptr) {
		return;
	}
	open.clip_minder = deluge::ports::view::root().clip_minder;
	open.clip = open.clip_minder ? clip : nullptr;
	open.performance_root = deluge::ports::view::root_is(deluge::ui::scenes::root_kind::kPerformance);
	open.session_root = deluge::ports::view::root_is(deluge::ui::scenes::root_kind::kSession);
	// With the guest open the press reads the latch as the last close and the presses since left it: a Settings menu
	// over a kit's keyboard screen edits the kit's own effects only when a pad was played since then.
	const menu::MenuContext ctx = resolveContext(open.clip, facts.x & 1, open.performance_root, !open.clip_minder,
	                                             open.session_root, entry().kit_global_fx());
	facts.editing_nothing = !ctx.resolved && !ctx.is_drum;
	if (facts.editing_nothing) {
		return;
	}
	facts.coming_soon = menu::shortcut_coming_soon(ctx.root, facts.x, facts.y);
	const menu::Node* const padNode =
	    menu::shortcut_node(ctx.root, menu::shortcuts_version(ctx), false, facts.x, facts.y);
	facts.has_pad_node = padNode != nullptr;
	facts.menu_over_automation =
	    deluge::app::guest().is_open() && deluge::ports::view::root_is(deluge::ui::scenes::root_kind::kAutomation);
	facts.pad_is_automation_item = padNode != nullptr && menu::is_automation_item(*padNode);
	facts.pad_is_sequence_direction = padNode == &menu::nodes::sequence_direction;
	facts.instrument_clip = clip->type == ClipType::INSTRUMENT;
	facts.horizontal_menus =
	    runtimeFeatureSettings.get(RuntimeFeatureSettingType::HorizontalMenus) == RuntimeFeatureStateToggle::On;
	facts.instrument_clip_root = deluge::ports::view::root_is(deluge::ui::scenes::root_kind::kInstrumentClip);
	facts.auditioned_rows = deluge::ports::note_edit::auditioned_count();
}

} // namespace

ActionResult menuShortcutPadAction(int32_t x, int32_t y, bool on) {
	// Legacy's first statement, ahead of every exit below: with the editor closed, any press it is asked about -- a
	// release, a sidebar pad, a note played on the keyboard screen, a clip view's edit pad -- rewrites the latch.
	if (!deluge::app::guest().is_open()) {
		entry().rewrite_on_press(currentSong != nullptr && kitAffectEntireNow(getCurrentClip()));
	}
	const bool shift = deluge::ports::view::shift_held();
	services::ShortcutPressFacts facts{.on = on,
	                                   .x = static_cast<uint8_t>(std::min(x, int32_t{kDisplayWidth})),
	                                   .y = static_cast<uint8_t>(y),
	                                   .shift = shift};
	const bool mainPadPress = on && x < kDisplayWidth;
	facts.root_keeps_pad = mainPadPress && shift && rootKeepsShortcutPad(x, y);
	ShortcutOpen open{};
	if (mainPadPress && !facts.root_keeps_pad) {
		facts.gate = shortcutGateOf(shortcutPadGate(shift));
		if (facts.gate == services::ShortcutGate::Shift || facts.gate == services::ShortcutGate::Audition) {
			shortcutFactsPastGate(facts, open);
		}
	}
	switch (services::shortcut_press(facts)) {
	case services::ShortcutPress::NotTaken:
		return ActionResult::NOT_DEALT_WITH;
	case services::ShortcutPress::Swallowed:
		return ActionResult::DEALT_WITH;
	case services::ShortcutPress::ComingSoon:
		(void)deluge::base::notify::notice_popup(deluge::l10n::String::STRING_FOR_UNIMPLEMENTED, 0, false);
		return ActionResult::DEALT_WITH;
	case services::ShortcutPress::NoteRowEditorOnPlayDirection:
		(void)instrumentClipOpenNoteRowEditor(/*play_direction=*/true);
		return ActionResult::DEALT_WITH;
	case services::ShortcutPress::OpenAtShortcut:
		// Opens, re-roots the open guest, or says its refusal; a kit row with no note row is refused silently, as
		// `setup()` refuses it.
		(void)openMenuAtShortcut(open.clip, x, y, open.performance_root, !open.clip_minder, open.session_root,
		                         /*kitGlobalFx=*/false);
		return ActionResult::DEALT_WITH;
	}
	return ActionResult::DEALT_WITH;
}

bool openShellDxColumn(int32_t op) {
	if (deluge::app::guest().is_open()) {
		deluge::ui::scenes::menu_scene().dx_column_press(op);
		return true;
	}
	// `openForOpOrGlobal`'s `setup(getCurrentClip(), this, 0)`, then the param, set after the screen began.
	menu::DxState dx = deluge::ui::scenes::menu_scene().state().dx;
	dx.param = menu::dx::column_param(dx.param, op, false);
	dx.blink_on_focus = true;
	deluge::ui::scenes::menu_scene().land_dx(dx);
	return openMenu(getCurrentClip(), 0, /*performanceView=*/false, /*sessionOrArrangerRoot=*/false,
	                /*sessionViewRoot=*/false, /*kitGlobalFx=*/false, MenuNode::DxParam);
}

namespace {

/// @brief Open the note-row editor on @p clip (`openShellNoteRowEditor`), its live presses left as they are.
bool openNoteRowEditorMenu(Clip* clip, bool onPlayDirection) {
	const bool guestOpen = deluge::app::guest().is_open();
	if (!guestOpen && !onPlayDirection) {
		return openMenu(clip, /*sourceIndex=*/0, /*performanceView=*/false, /*sessionOrArrangerRoot=*/false,
		                /*sessionViewRoot=*/false, /*kitGlobalFx=*/false, MenuNode::ContextRoot,
		                NoteMode::NoteRowEditor);
	}
	if (currentSong == nullptr) {
		return false;
	}
	menu::MenuContext ctx = resolveContext(clip, 0, false, false, false, false);
	// The open editor re-rooted, or play direction: the note-row editor named, which wipes nothing.
	const services::OpenPlan plan = entry().plan_open(ctx, {.node = services::OpenNode::ContextRoot,
	                                                        .note = services::NoteOpen::NoteRowEditor,
	                                                        .has_clip = clip != nullptr});
	if (plan.refused) {
		return false;
	}
	ctx.root = plan.root;
	const menu::Node* root = rootNodeFor(ctx);
	if (root == nullptr) {
		return false;
	}
	if (plan.clear_kit_affect_entire) {
		clearKitAffectEntireForNoteMode(ctx, clip);
	}
	// `noteRowEditorRootMenu.focusChild(&sequenceDirectionMenu)`, then `setup()`: on the open editor, or opening it.
	return openMenuGuest(*root, ctx, 0, nullptr, &menu::nodes::sequence_direction);
}

} // namespace

bool openShellNoteRowEditor(Clip* clip, bool onPlayDirection) {
	if (!openNoteRowEditorMenu(clip, onPlayDirection)) {
		return false;
	}
	// The editor takes the audition pads' releases, as `main`'s current UI does: its held audition is its row.
	deluge::app::ui_host().shell().forget_live_pads();
	return true;
}

void landMenuOnFileSelectorIfRecorderRefuses() {
	deluge::ui::scenes::menu_scene().arm_refused_recorder_landing(menu::nodes::file0_selector);
}

} // namespace deluge::gui::ui
