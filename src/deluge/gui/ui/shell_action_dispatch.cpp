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
/// @brief The guest's settings applications and the menu's close from outside it.

#include "gui/ui/shell_action_dispatch.h"

#include "definitions_cxx.hpp" // PerformanceEditingMode, StemExportType
#include "gui/ui/shell_runtime.h"
#include "gui/ui_timer_manager.h"
#include "gui/views/session_root.h"
#include "hid/display/oled.h"
#include "hid/display/oled_canvas/canvas.h"
#include "hid/display/screensaver.h" // Screensaver::settingsChanged, for reapplyLiveSettingsAfterReset
#include "io/midi/midi_settings_app.h"
#include "model/settings/runtime_feature_settings.h"
#include "processing/stem_export/stem_export.h"
#include "storage/flash_storage.h"
#include "ui/scenes/menu/menu_scene.h"
#include "ui/scenes/registry.h"
#include "ui/shell/scene.h" // SceneKind
#include "ui/widgets/core/style.h"
#include "util/notify.h"

#include "ui/scenes/menu/context.h"
import std;

namespace deluge::gui::ui {

using deluge::ui::scenes::menu_scene;
using deluge::ui::shell::SceneKind;

/// The menu leaves the guest's stack with `SceneStack::remove` rather than `pop`, so a popup or the working animation
/// over it stays, and `ShellHostUI::timerCallback` closes the guest once nothing stacked takes input. A `remove` of a
/// kind not stacked touches nothing.
void closePortedMenu() {
	(void)deluge::gui::ui::shellRuntime().shell().stack().remove(SceneKind::FirstApp);
}

bool stemExportRendersOffline() {
	return stemExport.renderingOffline();
}

bool hostInhibitsScreensaver() {
	return deluge::hid::display::OLED::isPermanentPopupPresent() || stemExport.processStarted;
}

void saveSettingsBeforeClose() {
	// main's `SoundEditor::inSettingsMenu` (`origin/main:src/deluge/gui/ui/sound_editor.cpp`) reads the navigation
	// record's root; the menu's is its context's, which outlives the stack on both close paths: `exitUI` removes the
	// input top before it closes, and `timerCallback` closes once nothing stacked takes input. Its writers are
	// `openMenu`, Shift+Select (`GlobalControls::handle_settings_menu`, reached only over a root scene) and a song
	// swap.
	if (deluge::ui::scenes::menu_scene().menu_context().root != deluge::ui::scenes::menu::MenuContext::Root::Settings) {
		return;
	}
	uiTimerManager.unsetTimer(TimerName::BACK_MENU_EXIT);
	deluge::base::notify::notice_working("Saving settings");
	FlashStorage::writeSettings();
	runtimeFeatureSettings.writeSettingsToFile();
	deluge::midi::settings::save();
	deluge::base::notify::notice_clear_working();
}

void pushShellHighlighting() {
	const MenuHighlighting stored = FlashStorage::accessibilityMenuHighlighting;
	deluge::hid::display::oled_canvas::Canvas::menuHighlightingInverts = stored != MenuHighlighting::NO_INVERSION;
	deluge::ui::widgets::core::Highlighting h = deluge::ui::widgets::core::Highlighting::PartialInversion;
	if (stored == MenuHighlighting::FULL_INVERSION) {
		h = deluge::ui::widgets::core::Highlighting::FullInversion;
	}
	else if (stored == MenuHighlighting::NO_INVERSION) {
		h = deluge::ui::widgets::core::Highlighting::NoInversion;
	}
	deluge::gui::ui::shellRuntime().shell().set_highlighting(h);
}

void pushShellRoundedCorners() {
	const bool rounded = runtimeFeatureSettings.isOn(RuntimeFeatureSettingType::RoundedCorners);
	deluge::hid::display::oled_canvas::Canvas::roundedCornersEnabled = rounded;
	deluge::gui::ui::shellRuntime().shell().set_rounded(rounded);
}

void reapplyLiveSettingsAfterReset() {
	pushShellHighlighting();
	deluge::hid::display::Screensaver::settingsChanged();
	// The setting alone: a latch made before the reset stays, as `Buttons`' does in main.
	deluge::gui::ui::shellRuntime().shell().lowering().adopt_shift_is_sticky(
	    runtimeFeatureSettings.isOn(RuntimeFeatureSettingType::ShiftIsSticky));
	menu_scene().set_horizontal_menus(runtimeFeatureSettings.isOn(RuntimeFeatureSettingType::HorizontalMenus));
}

} // namespace deluge::gui::ui
