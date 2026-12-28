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

#pragma once

/// @file
/// @brief Driving the shell's scenes from an integration scenario as the board does: its presses and turns, the ticks
///        that deliver them, what is on top, and the browser's selection.
///
/// The scenario's app takes the board's input as the firmware's does: a press is queued as a libdeluge event, the
/// app's ui pass lowers it into the shell, and the shell's tick delivers it to a scene and performs what a scene
/// parked (claims, imports, previews). The app loop runs that tick between scenario steps, but the headless sample
/// clock stands still, so nothing timed comes due there: not a long press, and not the render a scene files a load's
/// end from (a browser closing on its claim). A step that presses and reads the result, or waits on a scene, ticks it
/// here, moving the clock as it goes.
#include "app/composition.h"
#include "gui/ui/shell_runtime.h"
#include "model/favourite/favourite_manager.h"
#include "model/favourite/favourites_policy.h"
#include "support/shell_drive.h"
#include "ui/scenes/browser/browser_kind.h"
#include "ui/scenes/browser/browser_scene.h"
#include "ui/scenes/browser/core/file_browse.h"
#include "ui/scenes/context_menu/context_menu_scene.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"
#include "ui/shell/scene_stack.h"
#include "ui/shell/shell.h"
#include "ui/widgets/core/input.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>

namespace deluge::harness {

/// @p ms of the shell's ticks, a tick asked for at once: the clock moved a millisecond at a time, as the render moves
/// it, with the app's ui tick at each. At least `ShellDrive::kSettleMs`: a wake falls due once the clock is past it,
/// so the tick asked for a millisecond on runs at the second.
inline void guestTick(uint32_t ms = 10) {
	deluge::gui::ui::ShellRuntime::armTickSoon();
	deluge::test::ShellDrive::run(std::max(ms, deluge::test::ShellDrive::kSettleMs));
}

/// The shell's scene stack.
inline deluge::ui::shell::SceneStack& guestStack() {
	return deluge::app::legacy_app().shell().stack();
}

/// Whether a scene over the root has @p kind taking its input.
inline bool guestTop(deluge::ui::shell::SceneKind kind) {
	deluge::ui::shell::SceneStack& stack = guestStack();
	return stack.has_input_scene_above_root() && stack.input_top().kind() == kind;
}

inline bool browserOnTop() {
	return guestTop(deluge::ui::scenes::browser::kBrowserSceneKind);
}

/// Every scene over the root left, and the tick that closes the guest once nothing over the root takes input. Not
/// BACK: a BACK each scene also takes as its own press (a browser goes up a folder) would move what a scenario's next
/// stage starts from.
inline void guestClose() {
	guestStack().pop_to_root();
	guestTick();
}

/// A short press of @p button, lowered into the shell by a ui pass; the app loop's tick delivers it.
inline void guestTap(deluge::ui::shell::ButtonId button) {
	using deluge::test::ShellDrive;
	ShellDrive::queue_button(button, true);
	ShellDrive::queue_button(button, false);
	ShellDrive::pass();
}

/// A short press of @p button, and the ticks that deliver it.
inline void guestPress(deluge::ui::shell::ButtonId button) {
	guestTap(button);
	guestTick();
}

/// Whether a scene over the root takes input: what legacy called the guest being open.
inline bool guestOpen() {
	return guestStack().has_input_scene_above_root();
}

/// The Select encoder's short press, as a user's press delivers it.
inline void guestSelect() {
	guestPress(deluge::ui::shell::ButtonId::SelectEnc);
}

inline void guestBack() {
	guestPress(deluge::ui::shell::ButtonId::Back);
}

/// @p detents of the Select encoder, and @p ms of the ticks that deliver them.
inline void guestTurn(int32_t detents, uint32_t ms = 10) {
	deluge::test::ShellDrive::queue_turn(deluge::ui::widgets::core::EncoderRole::Select, detents);
	deluge::test::ShellDrive::pass();
	guestTick(ms);
}

/// A pad struck at @p velocity (0 lets it go), and @p ms of the ticks that deliver it.
inline void guestPad(uint8_t x, uint8_t y, uint8_t velocity, uint32_t ms = 10) {
	deluge::test::ShellDrive::queue_pad(x, y, velocity);
	deluge::test::ShellDrive::pass();
	guestTick(ms);
}

/// @p button pressed (@p on) or let go, and @p ms of the ticks that deliver it.
inline void guestButton(deluge::ui::shell::ButtonId button, bool on, uint32_t ms = 10) {
	deluge::test::ShellDrive::queue_button(button, on);
	deluge::test::ShellDrive::pass();
	guestTick(ms);
}

/// Select held past the browser's long press, then let go: the context menu for what the browser chooses for.
inline void guestLongPressSelect() {
	using deluge::test::ShellDrive;
	ShellDrive::queue_button(deluge::ui::shell::ButtonId::SelectEnc, true);
	ShellDrive::pass();
	for (uint32_t t = 0; t <= deluge::ui::scenes::browser::kLongPressMs + 20; t += 10) {
		guestTick();
	}
	ShellDrive::queue_button(deluge::ui::shell::ButtonId::SelectEnc, false);
	ShellDrive::pass();
	guestTick();
}

/// Turn the context menu onto @p option (its index in the menu's option table, as legacy's `currentOption`) and
/// accept it.
/// @return Whether the menu reached the option; nothing is accepted when it did not.
inline bool guestPickOption(uint8_t option) {
	auto& menu = deluge::ui::scenes::context_menu::context_menu_scene();
	for (int32_t i = 0; i < 8 && menu.selected_option() != option; i++) {
		guestTurn(1);
	}
	if (menu.selected_option() != option) {
		return false;
	}
	guestSelect();
	return true;
}

/// The browser's selected item's name, its extension included, as legacy's `getCurrentFileItem()->filename`. Empty
/// with no browser on top or nothing selected.
inline std::string guestSelectedName() {
	if (!browserOnTop()) {
		return {};
	}
	const auto entry = deluge::ui::scenes::browser::browser_scene().entry_at(
	    deluge::ui::scenes::browser::browser_scene().file_index());
	return entry.has_value() ? std::string{entry->name} : std::string{};
}

/// Turn the browser's select encoder onto @p name in the folder it lists: one fast turn, so that only the item it
/// lands on is previewed, as a user's spin of the encoder previews only where it stops.
/// @return Whether the browser's selection is @p name.
inline bool guestTurnTo(std::string_view name) {
	auto& browser = deluge::ui::scenes::browser::browser_scene();
	for (int32_t attempt = 0; attempt < 4 && guestSelectedName() != name; attempt++) {
		int32_t found = -1;
		for (int32_t i = 0; i < browser.entry_count(); ++i) {
			if (browser.entry_at(i)->name == name) {
				found = i;
				break;
			}
		}
		if (found < 0) {
			return false;
		}
		const int32_t offset = found - browser.file_index();
		guestTurn(std::clamp<int32_t>(offset, -63, 63));
	}
	return guestSelectedName() == name;
}

/// The browser's current folder joined with its selected item's name: the path a Select would claim.
inline std::string guestSelectedPath() {
	const std::string name = guestSelectedName();
	return name.empty() ? std::string{}
	                    : std::string{deluge::ui::scenes::browser::browser_scene().current_dir()} + "/" + name;
}

/// Land the browser on @p path from a favourite, as a user lands on a file they saved: once the bank has loaded, the
/// file is put in slot 0, KEYBOARD keeps the keyboard and its favourites row up, and the slot's pad is pressed. The
/// recall lists the file's folder by its path and selects the file in it, as legacy's `setFileByFullPath` does; the
/// caller waits that listing out, then lets the keyboard go (`guestHideKeyboard`).
/// @return False while the bank is still loading, with nothing pressed.
inline bool guestRecallFavourite(std::string_view path) {
	if (favouritesManager.bankState() != deluge::favourites::BankState::Loaded) {
		return false;
	}
	favouritesManager.setFavorite(0, FavouritesManager::favouriteDefaultColor, std::string{path});
	auto& browser = deluge::ui::scenes::browser::browser_scene();
	if (!browser.keyboard_always_visible()) {
		guestPress(deluge::ui::shell::ButtonId::Keyboard);
	}
	const auto row = static_cast<uint8_t>(browser.favourite_row());
	guestPad(0, row, 64);
	guestPad(0, row, 0);
	return true;
}

/// KEYBOARD again, once a recall's listing is in: the keyboard goes back to showing only while typing.
inline void guestHideKeyboard() {
	if (browserOnTop() && deluge::ui::scenes::browser::browser_scene().keyboard_always_visible()) {
		guestPress(deluge::ui::shell::ButtonId::Keyboard);
	}
}

} // namespace deluge::harness
