/*
 * Copyright © 2014-2023 Synthstrom Audible Limited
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

#include "gui/ui/ui.h"
#include "gui/ui/legacy_ui_modes.h"
#include "gui/ui/root_ui.h"
#include "gui/ui/shell_host_ui.h"
#include "gui/ui/shell_root_view.h"
#include "gui/ui/shell_runtime.h"
#include "ports/note_edit_seam.h"
#include "ports/view.h"
import std.compat;
import deluge.midi.device;

namespace {

/// @return The kind of the app's root scene; none with no root scene up.
std::optional<deluge::ports::view::RootKind> app_root_kind() {
	return deluge::gui::ui::shellRuntime().rootKind();
}

/// @brief The root is about to change: the outgoing root's note surface goes with it, and the incoming clip view takes
///        its own as it opens.
void give_up_root_surface() {
	if (const std::optional<deluge::ports::note_edit::Surface> root = deluge::ports::note_edit::root_surface()) {
		deluge::ports::note_edit::give_up(*root);
	}
}

} // namespace

// Called when we navigate between "root" UIs: the session and arranger, the clip views, automation, performance,
// the keyboard. The guest over the old root goes with it, as the new root's stack replaces everything but the popups.
bool change_root(deluge::ports::view::RootKind kind) {
	if (!deluge::gui::ui::shellRuntime().hasRootScene(kind)) {
		return false;
	}
	give_up_root_surface();
	shellHostUI.setOpen(false);
	deluge::gui::ui::send_engine_decisions();

	deluge::gui::ui::ShellRuntime::cancelWake();
	(void)deluge::gui::ui::shellRootView.open(kind);
	// What PLAY starts from follows the shell's root, which the view's opening moved.
	deluge::gui::ui::send_play_target();

	deluge::ports::view::redraw_screen();
	return true;
}

deluge::gui::ui::ShellRootView* root_view_if(deluge::ports::view::RootKind kind) {
	return app_root_kind() == kind ? &deluge::gui::ui::shellRootView : nullptr;
}

void seat_root(deluge::ports::view::RootKind kind) {
	give_up_root_surface();
	deluge::gui::ui::shellRuntime().seatRoot(kind, false);
	shellHostUI.setOpen(false);
	deluge::gui::ui::send_engine_decisions();
	deluge::gui::ui::send_play_target();
}

void seat_root_beneath(deluge::ports::view::RootKind kind) {
	give_up_root_surface();
	deluge::gui::ui::shellRuntime().seatRoot(kind, true);
	deluge::gui::ui::send_engine_decisions();
	deluge::gui::ui::send_play_target();
}

void open_root_beneath(deluge::ports::view::RootKind kind) {
	deluge::gui::ui::shellRootView.openInBackground(kind);
}

namespace deluge::gui::ui {

void guestClosed() {
	if (!shellHostUI.isOpen() || !app_root_kind()) {
		return;
	}
	shellHostUI.setOpen(false);
	send_engine_decisions();

	ShellRuntime::cancelWake();
	shellRootView.focusRegained();
	deluge::ports::view::redraw_screen();
}

void tickCurrentHost() {
	switch (const std::optional<Host> host = shellRuntime().currentHost(); host.value_or(Host::Root)) {
	case Host::Guest:
		(void)shellHostUI.timerCallback();
		break;
	case Host::Root:
		if (host) {
			(void)shellRootView.timerCallback();
		}
		break;
	}
}

void runRootFrame() {
	if (shellRuntime().currentHost() == Host::Root) {
		shellRootView.graphicsRoutine();
	}
}

// The guest is open while it opens, as what it wakes reads it current.
bool openGuest() {
	const bool wasOpen = shellHostUI.isOpen();
	shellHostUI.setOpen(true);
	send_engine_decisions();

	ShellRuntime::cancelWake();
	const bool success = shellHostUI.opened();

	if (!success) {
		shellHostUI.setOpen(wasOpen);
		send_engine_decisions();
		if (const std::optional<Host> current = shellRuntime().currentHost(); current == Host::Guest) {
			shellHostUI.focusRegained();
		}
		else if (current == Host::Root) {
			shellRootView.focusRegained();
		}
	}
	deluge::ports::view::redraw_screen();
	return success;
}

} // namespace deluge::gui::ui

namespace {
UITeardownHook uiTeardownHook = nullptr;
} // namespace

void setUITeardownHook(UITeardownHook hook) {
	uiTeardownHook = hook;
}

void nullifyUIs() {
	if (uiTeardownHook != nullptr) {
		uiTeardownHook();
	}
	// Every UI down, the root's scene too, whatever the hook did: the root view that follows opens its own.
	deluge::gui::ui::shellRuntime().takeDownScenes();
	shellHostUI.setOpen(false);
	deluge::gui::ui::send_play_target();
	give_up_root_surface();
	deluge::gui::ui::send_engine_decisions();
	(void)deluge::ports::view::take_screen_redraw(); // nothing is up to redraw
}
