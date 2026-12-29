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
#include "base/notify/dirty_set.h"
#include "definitions_cxx.hpp"
#include "gui/ui/legacy_ui_modes.h"
#include "gui/ui/notify_drain.h"
#include "gui/ui/root_ui.h"
#include "gui/ui/shell_host_ui.h"
#include "gui/ui/shell_root_view.h"
#include "gui/ui/shell_runtime.h"
#include "hid/display/oled.h"
#include "hid/display/oled_canvas/canvas.h"
#include "hid/led/pad_leds.h"
#include "libdeluge/control_surface.h"
#include "ports/note_edit_seam.h"
#include "ports/view.h"
import std.compat;
import deluge.base.profile;
import deluge.midi.device;

using deluge::hid::display::OLED;
using namespace deluge::site::literals;

UI::UI() {
	oledShowsUIUnderneath = false;
}

void UI::graphicsRoutine() {
	::UI* const root = deluge::gui::ui::shellRuntime().rootHost();
	// A root that is the current UI and keeps this base has no view underneath to run.
	if (root != nullptr && root != this && canSeeViewUnderneath()) {
		root->graphicsRoutine();
	}
}

void UI::displayOrLanguageChanged() {
	renderUIsForOled();
}

namespace {
/// @brief The legacy UIs over the shell's stack, bottom first: the view that hosts the shell's root scene, then the
///        guest while it is open over it. The shell's stack is the one record of the root; the guest's own flag is the
///        record of the guest.
struct Layers {
	std::array<UI*, 2> at{};
	int32_t n = 0;
};

/// @return The kind of the app's root scene; none with no root scene up.
std::optional<deluge::ports::view::RootKind> app_root_kind() {
	return deluge::gui::ui::shellRuntime().rootKind();
}

Layers layers() {
	Layers l;
	if (app_root_kind()) {
		l.at[l.n++] = &deluge::gui::ui::shellRootView;
	}
	if (shellHostUI.isOpen()) {
		l.at[l.n++] = &shellHostUI;
	}
	return l;
}

/// @brief The root is about to change: the outgoing root's note surface goes with it, and the incoming clip view takes
///        its own as it opens.
void give_up_root_surface() {
	if (const std::optional<deluge::ports::note_edit::Surface> root = deluge::ports::note_edit::root_surface()) {
		deluge::ports::note_edit::give_up(*root);
	}
}

} // namespace

/**
 * @brief Get the greyout rows and columns for the current UI
 *
 * @return std::pair<uint32_t, uint32_t> a pair with [rows, columns]
 */
std::pair<uint32_t, uint32_t> getUIGreyoutColsAndRows() {
	uint32_t cols = 0;
	uint32_t rows = 0;
	const Layers l = layers();
	for (int32_t u = l.n - 1; u >= 0; u--) {
		if (l.at[u]->getGreyoutColsAndRows(&cols, &rows)) {
			return std::make_pair(cols, rows);
		}
	}
	return std::make_pair(0, 0);
}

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
	PadLEDs::reassessGreyout();
	(void)deluge::gui::ui::shellRootView.open(kind);
	// What PLAY starts from follows the shell's root, which the view's opening moved.
	deluge::gui::ui::send_play_target();

	renderUIsForOled();
	return true;
}

RootUI* root_view_if(deluge::ports::view::RootKind kind) {
	return app_root_kind() == kind ? &deluge::gui::ui::shellRootView : nullptr;
}

void seat_root(deluge::ports::view::RootKind kind) {
	give_up_root_surface();
	deluge::gui::ui::shellRuntime().seatRoot(kind, false);
	shellHostUI.setOpen(false);
	deluge::gui::ui::send_engine_decisions();
	deluge::gui::ui::send_play_target();
	PadLEDs::reassessGreyout();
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

void guestClosed(::UI& guest) {
	RootUI* const root = app_root_kind() ? &shellRootView : nullptr;
	if (!shellHostUI.isOpen() || root == nullptr) {
		return;
	}
	bool redrawMainPads = guest.renderMainPads();
	bool redrawSidebar = guest.renderSidebar();

	shellHostUI.setOpen(false);
	send_engine_decisions();

	ShellRuntime::cancelWake();
	PadLEDs::reassessGreyout();
	root->focusRegained();
	renderUIsForOled();

	const bool redrawMainPadsOrig = redrawMainPads;
	const bool redrawSidebarOrig = redrawSidebar;
	if (redrawMainPads) {
		redrawMainPads = !root->renderMainPads(0xFFFFFFFF, PadLEDs::image, PadLEDs::occupancyMask);
	}
	if (redrawSidebar) {
		redrawSidebar = !root->renderSidebar(0xFFFFFFFF, PadLEDs::image, PadLEDs::occupancyMask);
	}
	if (redrawMainPadsOrig) {
		PadLEDs::sendOutMainPadColours();
	}
	if (redrawSidebarOrig) {
		PadLEDs::sendOutSidebarColours();
	}
}

// The guest is open while it opens, as what it wakes reads it current.
bool openGuest() {
	const bool wasOpen = shellHostUI.isOpen();
	shellHostUI.setOpen(true);
	send_engine_decisions();

	ShellRuntime::cancelWake();
	PadLEDs::reassessGreyout();
	const bool success = shellHostUI.opened();

	if (!success) {
		shellHostUI.setOpen(wasOpen);
		send_engine_decisions();
		PadLEDs::reassessGreyout();
		if (::UI* const current = shellRuntime().currentHost(); current != nullptr) {
			current->focusRegained();
		}
	}
	renderUIsForOled();
	return success;
}

} // namespace deluge::gui::ui

bool doesOLEDNeedRendering = false;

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
	doesOLEDNeedRendering = false;
}

void renderUIsForOled() {
	doesOLEDNeedRendering = true;
}

uint32_t whichMainRowsNeedRendering = 0;
uint32_t whichSideRowsNeedRendering = 0;
static uint32_t whichMainRowsNeedRefinement = 0;

void clearPendingUIRendering() {
	whichMainRowsNeedRendering = whichSideRowsNeedRendering = 0;
	whichMainRowsNeedRefinement = 0;
}

void retryMainPadRendering(uint32_t whichRows) {
	whichMainRowsNeedRefinement |= whichRows;
}

namespace {

/// @brief The shell draws the pads: a request for rows is its grid fact for them, the main pads for @p whichMainRows
///        and the sidebar for @p whichSideRows, and a tick soon to draw them.
void repaintGrid(uint32_t whichMainRows, uint32_t whichSideRows) {
	if (whichMainRows != 0) {
		deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
	}
	if (whichSideRows != 0) {
		deluge::base::notify::raise(deluge::base::notify::Dirty::GridSidebar);
	}
	if (whichMainRows != 0 || whichSideRows != 0) {
		deluge::gui::ui::ShellRuntime::armTickSoon();
	}
}

} // namespace

void renderingNeededRegardlessOfUI(uint32_t whichMainRows, uint32_t whichSideRows) {
	whichMainRowsNeedRendering |= whichMainRows;
	whichSideRowsNeedRendering |= whichSideRows;
	repaintGrid(whichMainRows, whichSideRows);
}

void uiNeedsRendering(UI* ui, uint32_t whichMainRows, uint32_t whichSideRows) {

	// We might be in the middle of an audio routine or something, so just see whether the selected bit of the UI is
	// visible

	const Layers l = layers();
	for (int32_t u = l.n - 1; u >= 0; u--) {
		UI* thisUI = l.at[u];
		if (ui == thisUI) {
			whichMainRowsNeedRendering |= whichMainRows;
			whichSideRowsNeedRendering |= whichSideRows;
			repaintGrid(whichMainRows, whichSideRows);
			break;
		}

		if (whichMainRows && thisUI->renderMainPads()) {
			whichMainRows = 0;
		}
		if (whichSideRows && thisUI->renderSidebar()) {
			whichSideRows = 0;
		}

		if (!whichMainRows && !whichSideRows) {
			break;
		}
	}
}

void rootNeedsRendering(uint32_t whichMainRows, uint32_t whichSideRows) {
	if (::UI* const root = deluge::gui::ui::shellRuntime().rootHost(); root != nullptr) {
		uiNeedsRendering(root, whichMainRows, whichSideRows);
	}
}

void topNeedsRendering(uint32_t whichMainRows, uint32_t whichSideRows) {
	if (::UI* const top = deluge::gui::ui::shellRuntime().currentHost(); top != nullptr) {
		uiNeedsRendering(top, whichMainRows, whichSideRows);
	}
}

void doAnyPendingGridRendering() {

	if (!whichMainRowsNeedRendering && !whichSideRowsNeedRendering && !whichMainRowsNeedRefinement) {
		return;
	}

	// Make a local copy of our instructions
	uint32_t mainRowsNow = whichMainRowsNeedRendering | whichMainRowsNeedRefinement;
	uint32_t sideRowsNow = whichSideRowsNeedRendering;

	// Clear only the requests being handled, so renders can enqueue more work.
	whichMainRowsNeedRendering &= ~mainRowsNow;
	whichMainRowsNeedRefinement &= ~mainRowsNow;
	whichSideRowsNeedRendering = 0;
	if (!mainRowsNow && !sideRowsNow) {
		return; // a timeline scroll holds the main pads, and the sidebar asked for nothing
	}

	const auto profiled = deluge::profile::ui::span("grid"_f);
	const Layers l = layers();
	for (int32_t u = l.n - 1; u >= 0; u--) {

		if (!mainRowsNow && !sideRowsNow) {
			break;
		}

		UI* thisUI = l.at[u];

		if (mainRowsNow) {
			bool usedUp = thisUI->renderMainPads(mainRowsNow, PadLEDs::image, PadLEDs::occupancyMask);
			if (usedUp) {
				// Refinement requests leave a usable frame. Ordinary redraw requests still invalidate it.
				if (!whichMainRowsNeedRendering) {
					PadLEDs::sendOutMainPadColours();
				}
				mainRowsNow = 0;
			}
		}

		if (sideRowsNow) {
			bool usedUp = thisUI->renderSidebar(sideRowsNow, PadLEDs::image, PadLEDs::occupancyMask);
			if (usedUp) {
				if (!whichSideRowsNeedRendering) {
					PadLEDs::sendOutSidebarColours();
				}
				sideRowsNow = 0;
			}
		}
	}
}

void doAnyPendingOLEDRendering() {
	if (doesOLEDNeedRendering) {
		const auto profiled = deluge::profile::ui::span("oled"_f);
		const Layers l = layers();
		int32_t u = l.n - 1;
		while ((u > 0) && l.at[u]->oledShowsUIUnderneath) {
			u--;
		}

		OLED::clearMainImage();
		u = std::max<int32_t>(u, 0);
		for (; u < l.n; u++) {
			OLED::stopScrollingAnimation();
			l.at[u]->renderOLED(deluge::hid::display::OLED::main);
		}

		// Don't need to mark dirty because clearMainImage has already done that for us

		doesOLEDNeedRendering = false;
	}

	OLED::sendMainImage();
}

bool pendingUIRenderingLock = false;

void doAnyPendingUIRendering() {
	if (pendingUIRenderingLock) {
		return; // There's no point going in here multiple times inside each other
	}

	ReentryLockHold hold{pendingUIRenderingLock};

	// Before the pad-output-space gate, not after: notices and playback-hook edges (count-in, the cull-alert LED
	// blink) must never be starved by pad TX back-pressure, and the drain's ring is only 16 deep, so a notice delayed
	// long enough is overwritten, not merely late. Under the lock, so a render the drain triggers cannot re-enter
	// this function and drain a second time in the same pass.
	drain_notifications();

	if (deluge_control_pad_output_space() > (kNumBytesInMainPadRedraw + kNumBytesInSidebarRedraw) * 2) {
		// Trialling the *2 to fix flickering when flicking through presets very fast
		doAnyPendingGridRendering();
		doAnyPendingOLEDRendering();
	}
}

#if ENABLE_MATRIX_DEBUG
EnumStringMap<UIType, util::to_underlying(UIType::UI_TYPE_COUNT)> uiTypeMap = {
    {{{UIType::ARRANGER, "arranger"},
	  {UIType::AUDIO_CLIP, "audio_clip"},
	  {UIType::AUTOMATION, "automation"},
	  {UIType::CONTEXT_MENU, "context_menu"},
	  {UIType::INSTRUMENT_CLIP, "instrument_clip"},
	  {UIType::KEYBOARD_SCREEN, "keyboard_screen"},
	  {UIType::LOAD_INSTRUMENT_PRESET, "load_instrument_preset"},
	  {UIType::LOAD_MIDI_DEVICE_DEFINITION, "load_midi_device_definition"},
	  {UIType::LOAD_PATTERN, "load_pattern"},
	  {UIType::LOAD_SONG, "load_song"},
	  {UIType::PERFORMANCE, "performance"},
	  {UIType::RENAME, "rename"},
	  {UIType::SAVE_INSTRUMENT_PRESET, "save_instrument_preset"},
	  {UIType::SAVE_KIT_ROW, "save_kit_row"},
	  {UIType::SAVE_MIDI_DEVICE_DEFINITION, "save_midi_device_definition"},
	  {UIType::SAVE_PATTERN, "save_pattern"},
	  {UIType::SAVE_SONG, "save_song"},
	  {UIType::SESSION, "session"},
	  {UIType::SHELL_HOST, "shell_host"}}}};

const char* UI::getUIName() {
	const UIType type = getUIType();
	// The empty stack's UI has no entry in the map.
	return type == UIType::NONE ? "none" : uiTypeMap(type);
}
#endif
