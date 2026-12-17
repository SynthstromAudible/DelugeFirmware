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

/// @file
/// @brief The application's scene table. See `registry.h`.

#include "ui/scenes/registry.h"

#include "ui/scenes/arranger/arranger_state.h"
#include "ui/scenes/browser/browser_kind.h"
#include "ui/scenes/pattern_load/pattern_load_scene.h"
#include "ui/scenes/preset_load/preset_load_scene.h"
#include "ui/scenes/save/save_scene.h"
#include "ui/scenes/song_load/song_load_scene.h"

#include "ui/scenes/arranger/arranger_scene.h"
#include "ui/scenes/audio_clip/audio_clip_scene.h"
#include "ui/scenes/automation/automation_scene.h"
#include "ui/scenes/browser/browser_scene.h"
#include "ui/scenes/context_menu/context_menu_scene.h"
#include "ui/scenes/instrument_clip/instrument_clip_scene.h"
#include "ui/scenes/keyboard/keyboard_scene.h"
#include "ui/scenes/marker/marker_scene.h"
#include "ui/scenes/menu/menu_scene.h"
#include "ui/scenes/menu/node_id.h"
#include "ui/scenes/menu/nodes/nodes.h"
#include "ui/scenes/overlay/count_in_scene.h"
#include "ui/scenes/overlay/param_popup_scene.h"
#include "ui/scenes/overlay/screensaver_scene.h"
#include "ui/scenes/performance/performance_scene.h"
#include "ui/scenes/recorder/recorder_scene.h"
#include "ui/scenes/rename/rename_scene.h"
#include "ui/scenes/session/session_scene.h"
#include "ui/scenes/slicing/slicer_scene.h"
#include "ui/shell/scene.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace deluge::ui::scenes {

uint16_t assigned_node_ids() {
	// `MenuScene` needs an id in three places -- `save_state`, `restore_state` and the shortcut-pad
	// jump -- and each answers 0, and quietly does nothing, until the tree is numbered. The registry is
	// where the application's menu tree becomes reachable, so it is where the tree gets numbered: one function-local
	// static, run once, before any `Shell` can reach the scene.
	//
	// Over `nodes::kAllRoots`: `MenuScene::roots()` first, in the same order, so every root keeps the id
	// `on_enter` and `restore_state` resolve; then the pages only a substitution or a chain reaches (the range picker,
	// the note editors, the menu groups), which a shortcut landing or a saved path must also be able to name.
	static const uint16_t kAssigned = menu::assign_node_ids(menu::nodes::kAllRoots);
	return kAssigned;
}

menu::MenuScene& menu_scene() {
	// Menu-time state, in SDRAM with the rest of `src/ui` (`scripts/layers.toml`'s placement): its remembered-row table
	// alone is 1.5 KB of on-chip SRAM otherwise.
	static menu::MenuScene scene;
	(void)assigned_node_ids();
	return scene;
}

deluge::ui::shell::SceneRegistry scene_registry() {
	// Built once, on first use, so the table is filled in before any `Shell` copies it and no
	// static-initialisation order question arises between this and `menu_scene()`'s own static.
	static const std::array<deluge::ui::shell::Scene*, deluge::ui::shell::kMaxSceneKinds> kByKind = [] {
		std::array<deluge::ui::shell::Scene*, deluge::ui::shell::kMaxSceneKinds> table{};
		table[static_cast<size_t>(deluge::ui::shell::SceneKind::FirstApp)] = &menu_scene();
		// `FirstApp + 1`, spelled by the scene itself (`rename::kRenameSceneKind`) rather than
		// recomputed here, so the slot and `RenameScene::kind()` cannot drift apart.
		table[static_cast<size_t>(rename::kRenameSceneKind)] = &rename::rename_scene();
		// `FirstApp + 2`, spelled by the scene itself for the same reason.
		table[static_cast<size_t>(context_menu::kContextMenuSceneKind)] = &context_menu::context_menu_scene();
		// `FirstApp + 3`, likewise.
		table[static_cast<size_t>(browser::kBrowserSceneKind)] = &browser::browser_scene();
		// `FirstApp + 4`, likewise.
		table[static_cast<size_t>(marker::kMarkerSceneKind)] = &marker::marker_scene();
		// `FirstApp + 5`, likewise.
		table[static_cast<size_t>(recorder::kRecorderSceneKind)] = &recorder::recorder_scene();
		// `FirstApp + 6`, likewise.
		table[static_cast<size_t>(overlay::kParamPopupSceneKind)] = &overlay::param_popup_scene();
		// `FirstApp + 7`, likewise.
		table[static_cast<size_t>(overlay::kCountInSceneKind)] = &overlay::count_in_scene();
		// `FirstApp + 8`, likewise.
		table[static_cast<size_t>(slicing::kSlicerSceneKind)] = &slicing::slicer_scene();
		// `FirstApp + 9`, likewise -- and the first entry in this table that is a ROOT scene
		// (`Scene::is_root()`), which is what makes `services::GlobalControls`'
		// `View::buttonAction` group reachable at all (`GlobalControls::handle`).
		table[static_cast<size_t>(audio_clip::kAudioClipSceneKind)] = &audio_clip::audio_clip_scene();
		// `FirstApp + 10`: the save browser.
		table[static_cast<size_t>(save::kSaveSceneKind)] = &save::save_scene();
		// `FirstApp + 11`: the song browser.
		table[static_cast<size_t>(song_load::kSongLoadSceneKind)] = &song_load::song_load_scene();
		// `FirstApp + 12`: the preset load browser.
		table[static_cast<size_t>(preset_load::kPresetLoadSceneKind)] = &preset_load::preset_load_scene();
		// `FirstApp + 13`: the pattern load browser.
		table[static_cast<size_t>(pattern_load::kPatternLoadSceneKind)] = &pattern_load::pattern_load_scene();
		// `FirstApp + 14`: the performance view, a root scene.
		table[static_cast<size_t>(performance::kPerformanceSceneKind)] = &performance::performance_scene();
		// `FirstApp + 15`: the keyboard view, a root scene.
		table[static_cast<size_t>(keyboard::kKeyboardSceneKind)] = &keyboard::keyboard_scene();
		// `FirstApp + 16`: the session view, a root scene.
		table[static_cast<size_t>(session::kSessionSceneKind)] = &session::session_scene();
		// `FirstApp + 17`: the arranger, a root scene.
		table[static_cast<size_t>(arranger::kArrangerSceneKind)] = &arranger::arranger_scene();
		// `FirstApp + 18`: the instrument clip view, a root scene.
		table[static_cast<size_t>(instrument_clip::kInstrumentClipSceneKind)] =
		    &instrument_clip::instrument_clip_scene();
		// `FirstApp + 19`: the automation view, a root scene.
		table[static_cast<size_t>(automation::kAutomationSceneKind)] = &automation::automation_scene();
		// `SceneKind::Screensaver` -- one of the SHELL's own kinds, not `FirstApp + N`, because
		// `shell::Screensaver` pushes it by name (`Screensaver::tick`). The shell overwrites
		// the `Popup`/`Console`/`Working`/`Loading`/`Notification` slots with its own instances but deliberately
		// leaves this one alone (the `Shell` constructor), so this entry is the one that makes
		// that service's push succeed.
		table[static_cast<size_t>(overlay::kScreensaverSceneKind)] = &overlay::screensaver_scene();
		// Numbered here as well as in `menu_scene()`, so building the table is enough on its
		// own -- `menu_scene()` already ran above, this is the belt to that braces and costs one
		// load of an initialised static.
		(void)assigned_node_ids();
		return table;
	}();
	return deluge::ui::shell::SceneRegistry{std::span<deluge::ui::shell::Scene* const>{kByKind}};
}

} // namespace deluge::ui::scenes
