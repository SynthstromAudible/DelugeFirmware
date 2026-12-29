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

#pragma once

import std.compat;

namespace deluge::gui::ui {
/// @brief Tells the engine the decisions made of the UI's state (whether notes record now, whether an undo step may
///        open, whether a stutter may begin), so the engine reads none of the UI. The UI stack (`ui.cpp`), the shell's
///        scene stack and the note-edit owner (observers installed by the shell host) call it on each change, and the
///        UI job after each pass, for what scenes and services hold (`deluge::ports::view::gestures`).
void send_engine_decisions();
} // namespace deluge::gui::ui

/// Set while pad and OLED rendering (or a session-view scroll setup) is running, so a nested render or a
/// horizontal-encoder action arriving inside it is refused rather than re-entering.
extern bool pendingUIRenderingLock;

/// Holds a re-entry lock for its lifetime: sets the flag on construction and clears it on every exit path.
class ReentryLockHold {
public:
	explicit ReentryLockHold(bool& lock) : lock_{lock} { lock_ = true; }
	~ReentryLockHold() { lock_ = false; }
	ReentryLockHold(const ReentryLockHold&) = delete;
	ReentryLockHold& operator=(const ReentryLockHold&) = delete;

private:
	bool& lock_;
};

namespace deluge::gui::ui {
/// @brief Open the guest (`shellHostUI`) over the root view.
/// @return Whether it opened; on a refusal whatever was current before takes focus again.
bool openGuest();
/// @brief The guest has left the root view: the root's focus comes back. The last step of the guest's close
///        (`ShellHostUI::closeGuest`).
void guestClosed();
/// @brief The current host's tick: the guest's while it is open over the root view, else the root view's; none
///        between songs.
void tickCurrentHost();
/// @brief The root view's per-frame steps, while it is the current host.
void runRootFrame();
} // namespace deluge::gui::ui
/// @brief Take every UI down, as a song load or a song clear does before the outgoing song goes.
///
/// The installed teardown hook (`setUITeardownHook`) runs first, while the stack is still whole.
void nullifyUIs();
/// @brief What `nullifyUIs()` runs before it empties the stack: a UI that holds state of its own beyond the stack
///        ends it there, since nothing calls a UI that is no longer open.
using UITeardownHook = void (*)();
/// @brief Install @p hook, or none (null).
void setUITeardownHook(UITeardownHook hook);

void doAnyPendingUIRendering();

void renderUIsForOled();
