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

#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "hid/button.h"
#include "hid/display/oled_canvas/canvas.h"
import std.compat;

import deluge.midi.device;
import deluge.ui.gfx.color;

class ClipMinder;
class RootUI;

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

#define LONG_PRESS_DURATION 400
class UI {
public:
	virtual ~UI() = default;
	UI();

	virtual ActionResult padAction(int32_t x, int32_t y, int32_t velocity) { return ActionResult::DEALT_WITH; }
	virtual ActionResult buttonAction(deluge::hid::Button b, bool on) { return ActionResult::NOT_DEALT_WITH; }
	virtual ActionResult horizontalEncoderAction(int32_t offset) { return ActionResult::DEALT_WITH; }
	virtual ActionResult verticalEncoderAction(int32_t offset) { return ActionResult::DEALT_WITH; }
	virtual void selectEncoderAction(int8_t offset) {}
	/// @brief The tempo encoder turned. A UI that uses it (quantize over held auditions) answers DEALT_WITH; the
	/// default
	///        leaves it to the playback handler's tempo.
	/// @param offset The detents turned.
	/// @param encoderButtonPressed Whether the tempo encoder is held down.
	/// @param shiftButtonPressed Whether SHIFT is held.
	virtual ActionResult tempoEncoderAction(int8_t offset, bool encoderButtonPressed, bool shiftButtonPressed) {
		return ActionResult::NOT_DEALT_WITH;
	}
	virtual void modEncoderAction(int32_t whichModEncoder, int32_t offset);
	virtual void modButtonAction(uint8_t whichButton, bool on);
	virtual void modEncoderButtonAction(uint8_t whichModEncoder, bool on);

	virtual void graphicsRoutine();
	virtual ActionResult timerCallback() { return ActionResult::DEALT_WITH; }
	/// @brief Whether the UI's own state refuses an undo or redo now, beyond the UI modes the action log reads (a
	///        hosted scene's hold, which the legacy mode word does not carry).
	[[nodiscard]] virtual bool refuses_reversion() const { return false; }
	/// @brief Whether the UI's own state refuses RECORD's toggle of recording now, beyond the UI modes the transport
	///        reads (a hosted scene's hold).
	[[nodiscard]] virtual bool refuses_record_toggle() const { return false; }

	virtual bool opened() {
		focusRegained();
		return true;
	}

	virtual void focusRegained() {}
	// the `display` and/or `chosenLanguage` object changed. redraw accordingly.
	virtual void displayOrLanguageChanged();
	virtual bool canSeeViewUnderneath() { return false; }
	/// Convert this clip to a clip minder. Returns true for views which manage a single clip,
	/// false for song level views
	virtual ClipMinder* toClipMinder() { return nullptr; }
	/// @brief This UI as a root view, or null for a UI that is not one.
	virtual RootUI* toRootUI() { return nullptr; }

	virtual void scrollFinished() {}
	virtual bool getGreyoutColsAndRows(uint32_t* cols, uint32_t* rows) {
		return false;
	} // Returning false means obey UI under me

	// When these return false it means they're transparent, showing what's underneath.
	// These *must* check whether image has been supplied - if not, just return, saying whether opaque or not.
	// Cos we need to be able to quiz these without actually getting any rendering done.
	virtual bool renderMainPads(uint32_t whichRows = 0,
	                            deluge::ui::gfx::Color image[][kDisplayWidth + kSideBarWidth] = nullptr,
	                            uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth] = nullptr,
	                            bool drawUndefinedArea = true) {
		return false;
	}
	virtual bool renderSidebar(uint32_t whichRows = 0,
	                           deluge::ui::gfx::Color image[][kDisplayWidth + kSideBarWidth] = nullptr,
	                           uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth] = nullptr) {
		return false;
	}
	// called when back is held, used to exit menus or similar full screen views completely
	/// returns whether a UI exited
	virtual ActionResult exitUI() { return ActionResult::DEALT_WITH; };
	void close();

	virtual void renderOLED(deluge::hid::display::oled_canvas::Canvas& canvas) = 0;
	bool oledShowsUIUnderneath;

	/// \brief When entering a UI (e.g. automationView), you may wish to open a different UI
	///        based on the current context (e.g. automationViewArranger, automationViewAudioClip, etc.)
	virtual UI* getUI() { return this; }
	/// \brief What type of UI is this? e.g. UIType::ARRANGER
	virtual UIType getUIType() = 0;
	/// \brief What context does UI relate to? e.g. UIType could be AUTOMATION but UIContextType could be
	///		   ARRANGER, AUDIO CLIP, INSTRUMENT CLIP
	virtual UIType getUIContextType() { return getUIType(); }
	/// \brief Whose params is this UI's context on? E.g. Automation View can use the song's owner when in
	///		   Arranger but the clip's owner when in a Clip.
	virtual UIModControllableContext getUIModControllableContext() { return UIModControllableContext::NONE; }
	virtual bool canDisplayFavourites() { return false; }
	virtual bool isFavouritesVisible() { return false; }
	virtual bool isBanksVisible() { return false; }

#if ENABLE_MATRIX_DEBUG
	const char* getUIName();
#endif

protected:
	UIType uiType;
};

// UIs

/// @brief True while a song load or a song clear has taken every UI down (nullifyUIs()), until the incoming song's
///        root UI is set -- and at boot, before the first root UI is set.
///
/// Input dispatchers ask this to route the gestures the load itself answers -- arming its swap, and the armed swap's
/// loop count -- to the load rather than to getCurrentUI().
bool uiStackEmpty();

/// @brief The UI on top of the stack.
///
/// Never null. While uiStackEmpty(), it is a UI that acts on nothing: the UIs that were open belong to the song being
/// replaced, which may already be freed. It compares unequal to every real UI, reports no clip minder, timeline view
/// or view underneath, and drops input, timers and rendering, except the mod encoders and mod buttons, which go
/// to the view.
UI* getCurrentUI();
/// @brief The view that hosts the shell's root scene; null with no root scene up (between songs).
RootUI* getRootUI();
/// @brief Close the guest (`shellHostUI`) over the root: the root's focus comes back. Nothing for any other UI.
void closeUI(UI* ui);
/// @brief Open the guest (`shellHostUI`) over the root.
/// @return Whether it opened; false for any other UI, which the stack does not hold.
bool openUI(UI* newUI);
/// @brief Whether @p ui is the root view or the open guest.
bool isUIOpen(UI* ui);
/// @brief The TRIPLETS LED as the root view shows it, while it takes input and is one of `main`'s timeline views;
///        nothing otherwise.
void refreshTripletsLed();
/// @brief Take every UI down, as a song load or a song clear does before the outgoing song goes.
///
/// The installed teardown hook (`setUITeardownHook`) runs first, while the stack is still whole.
void nullifyUIs();
/// @brief What `nullifyUIs()` runs before it empties the stack: a UI that holds state of its own beyond the stack
///        ends it there, since nothing calls a UI that is no longer open.
using UITeardownHook = void (*)();
/// @brief Install @p hook, or none (null).
void setUITeardownHook(UITeardownHook hook);
std::pair<uint32_t, uint32_t> getUIGreyoutColsAndRows();

void uiNeedsRendering(UI* ui, uint32_t whichMainRows = 0xFFFFFFFF, uint32_t whichSideRows = 0xFFFFFFFF);
/// @brief The root view's rows, as much of them as nothing over it draws; nothing with no root view up.
void rootNeedsRendering(uint32_t whichMainRows = 0xFFFFFFFF, uint32_t whichSideRows = 0xFFFFFFFF);
/// @brief The rows of whichever of the guest and the root view is on top.
void topNeedsRendering(uint32_t whichMainRows = 0xFFFFFFFF, uint32_t whichSideRows = 0xFFFFFFFF);
void renderingNeededRegardlessOfUI(uint32_t whichMainRows = 0xFFFFFFFF, uint32_t whichSideRows = 0xFFFFFFFF);
void clearPendingUIRendering();

// During rendering to PadLEDs::image, retry these rows without invalidating the frame just drawn.
// Only use when the current row is safe to display (e.g. a waveform awaiting more sample data).
void retryMainPadRendering(uint32_t whichRows);

void doAnyPendingUIRendering();

void renderUIsForOled();
