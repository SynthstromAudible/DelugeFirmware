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
#include "definitions_cxx.hpp"
#include "gui/ui/legacy_ui_modes.h"
#include "gui/ui/notify_drain.h"
#include "gui/ui/root_knobs.h"
#include "gui/ui/root_ui.h"
#include "gui/ui/shell_guest_knobs.h"
#include "gui/ui/shell_guest_services.h"
#include "gui/ui_timer_manager.h"
#include "hid/display/oled.h"
#include "hid/display/oled_canvas/canvas.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "io/midi/device_registry.h"
#include "libdeluge/control_surface.h"
#include "model/song/song.h"
#include "ports/note_edit_seam.h"
import std.compat;
import deluge.base.profile;
import deluge.midi.device;

using deluge::hid::display::OLED;
using namespace deluge::site::literals;

UI::UI() {
	oledShowsUIUnderneath = false;
}

void UI::modEncoderAction(int32_t whichModEncoder, int32_t offset) {
	deluge::gui::ui::root_knobs::turn(whichModEncoder, offset);
}

void UI::modButtonAction(uint8_t whichButton, bool on) {
	deluge::gui::ui::root_knobs::mod_button(whichButton, on);
}

void UI::modEncoderButtonAction(uint8_t whichModEncoder, bool on) {
	deluge::gui::ui::root_knobs::push(whichModEncoder, on);
}

bool UI::noteOnReceivedForMidiLearn(deluge::midi::GroupRef from, int32_t channelOrZone, int32_t note,
                                    int32_t velocity) {
	if (currentUIMode != UI_MODE_MIDI_LEARN) {
		return false;
	}
	deluge::gui::ui::learnNoteOn(deluge::midi::id_of(from.device()), channelOrZone, note, velocity);
	return true;
}

bool UI::pcReceivedForMidiLearn(deluge::midi::GroupRef /*from*/, int32_t /*channel*/, int32_t /*program*/) {
	// A program change learns nothing, but is taken while learning
	return currentUIMode == UI_MODE_MIDI_LEARN;
}

bool UI::ccReceivedForMidiLearn(deluge::midi::GroupRef from, int32_t channelOrZone, int32_t cc, int32_t value) {
	if (currentUIMode != UI_MODE_MIDI_LEARN) {
		return false;
	}
	deluge::gui::ui::learnCc(deluge::midi::id_of(from.device()), channelOrZone, cc, value);
	return true;
}

bool UI::pitchBendReceivedForMidiLearn(deluge::midi::GroupRef /*from*/, int32_t /*channel*/, uint8_t /*data1*/,
                                       uint8_t /*data2*/) {
	return false;
}

void UI::graphicsRoutine() {
	RootUI* rootUI = getRootUI();
	if (rootUI && canSeeViewUnderneath()) {
		rootUI->graphicsRoutine();
	}
}

void UI::displayOrLanguageChanged() {
	renderUIsForOled();
}

void UI::close() {
	closeUI(this);
}

constexpr size_t kUiNavigationHistoryLength = 16;
static std::array<UI*, kUiNavigationHistoryLength> uiNavigationHierarchy;

int32_t numUIsOpen = 0; // Will be 0 again during song load / swap

namespace {
/// @brief What getCurrentUI() reports while the UI stack is empty: a UI that acts on nothing.
///
/// The stack is empty while a song load or a song clear has taken every UI down, until the incoming song's root UI is
/// set. The UIs that were open belong to the outgoing song, which the load frees before it puts a UI back, so none of
/// them may be handed input, timers or rendering. Callers that only ask what the current UI is find no match here;
/// callers that act on it act on this, which does nothing -- except the mod encoders and mod buttons, which go to the
/// view as every UI's do by default: the view keeps the playing song's sound under the knobs until the swap, and the
/// swap's interaction side lets go of it (deluge::playback::songSwappedOut()).
class EmptyStackUI final : public UI {
public:
	void renderOLED(deluge::hid::display::oled_canvas::Canvas&) override {}
	UIType getUIType() override { return UIType::NONE; }
};

EmptyStackUI emptyStackUI;

/// @brief The root is about to change: the outgoing root's note surface goes with it, and the incoming clip view takes
///        its own as it opens.
void give_up_root_surface() {
	namespace note_edit = deluge::ports::note_edit;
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
	for (int32_t u = numUIsOpen - 1; u >= 0; u--) {
		bool useThis = uiNavigationHierarchy[u]->getGreyoutColsAndRows(&cols, &rows);
		if (useThis) {
			return std::make_pair(cols, rows);
		}
	}
	return std::make_pair(0, 0);
}

bool changeUIAtLevel(UI* newUI, int32_t level) {
	UI* oldUI = getCurrentUI();
	UI* oldRootUI = uiNavigationHierarchy[level];
	int32_t oldNumUIs = numUIsOpen;
	const std::optional<deluge::ports::note_edit::Surface> oldRootSurface = deluge::ports::note_edit::root_surface();
	if (level == 0) {
		give_up_root_surface();
	}
	uiNavigationHierarchy[level] = newUI;
	numUIsOpen = level + 1;
	deluge::gui::ui::send_engine_decisions();
	if (level == 0) {
		deluge::gui::ui::send_play_target();
	}

	uiTimerManager.unsetTimer(TimerName::UI_SPECIFIC);
	PadLEDs::reassessGreyout();
	bool success = newUI->opened();

	if (!success) {
		numUIsOpen = oldNumUIs;
		uiNavigationHierarchy[level] = oldRootUI;
		deluge::gui::ui::send_engine_decisions();
		if (level == 0 && oldRootSurface.has_value()) {
			deluge::ports::note_edit::take(*oldRootSurface); // the old root is back, with its note surface
		}
		PadLEDs::reassessGreyout();
		if (level == 0) {
			deluge::gui::ui::send_play_target();
		}
		oldUI->focusRegained();
	}
	return success;
}

// Called when we navigate between "root" UIs: the session and arranger, the clip views, automation, performance,
// the keyboard.
void changeRootUI(UI* newUI) {
	newUI = newUI->getUI();
	give_up_root_surface();
	uiNavigationHierarchy[0] = newUI;
	numUIsOpen = 1;
	deluge::gui::ui::send_engine_decisions();
	deluge::gui::ui::send_play_target();

	uiTimerManager.unsetTimer(TimerName::UI_SPECIFIC);
	PadLEDs::reassessGreyout();
	newUI->opened(); // These all can't fail, I guess.

	renderUIsForOled();
}

// Only called when setting up blank song, so don't worry about this
void setRootUILowLevel(UI* newUI) {
	newUI = newUI->getUI();
	give_up_root_surface();
	uiNavigationHierarchy[0] = newUI;
	numUIsOpen = 1;
	deluge::gui::ui::send_engine_decisions();
	deluge::gui::ui::send_play_target();
	PadLEDs::reassessGreyout();
}

bool changeUISideways(UI* newUI) {
	newUI = newUI->getUI();
	bool success = changeUIAtLevel(newUI, numUIsOpen - 1);
	renderUIsForOled();
	return success;
}

bool uiStackEmpty() {
	return numUIsOpen == 0;
}

UI* getCurrentUI() {
	if (uiStackEmpty()) {
		return &emptyStackUI;
	}
	return uiNavigationHierarchy[numUIsOpen - 1];
}

// This will be NULL while waiting to swap songs, so you'd better check for this anytime you're gonna call a function on
// the result!
RootUI* getRootUI() {
	if (numUIsOpen == 0) {
		return nullptr;
	}
	return (RootUI*)uiNavigationHierarchy[0];
}

RootUI* getRootViewIfAny() {
	return numUIsOpen == 0 ? nullptr : uiNavigationHierarchy[0]->toRootUI();
}

bool currentUIIsClipMinderScreen() {
	UI* currentUI = getCurrentUI();
	return (currentUI != nullptr && (currentUI->toClipMinder() != nullptr));
}

bool rootUIIsClipMinderScreen() {
	UI* rootUI = getRootUI();
	return (rootUI != nullptr && (rootUI->toClipMinder() != nullptr));
}

void swapOutRootUILowLevel(UI* newUI) {
	newUI = newUI->getUI();
	give_up_root_surface();
	uiNavigationHierarchy[0] = newUI;
	deluge::gui::ui::send_engine_decisions();
	deluge::gui::ui::send_play_target();
}

UI* getUIUpOneLevel(int32_t numLevelsUp) {
	if (numUIsOpen < (1 + numLevelsUp)) {
		return nullptr;
	}
	else {
		return uiNavigationHierarchy[numUIsOpen - 1 - numLevelsUp];
	}
}

// If UI not found, chaos
void closeUI(UI* uiToClose) {

	bool redrawMainPads = false;
	bool redrawSidebar = false;

	int32_t u;
	for (u = numUIsOpen - 1; u >= 1; u--) {

		UI* thisUI = uiNavigationHierarchy[u];
		redrawMainPads |= thisUI->renderMainPads();
		redrawSidebar |= thisUI->renderSidebar();

		if (thisUI == uiToClose) {
			break;
		}
	}

	// Not on the stack -- already closed, never opened, or the root. The loop above then ends at u == 0,
	// or below it with nothing open, and the lines below would read uiNavigationHierarchy[-1] and call
	// focusRegained() through whatever is there. clear_song.cpp documents the same failure worked around
	// locally; this closes it for every caller.
	if (u < 1) {
		return;
	}

	UI* newUI = uiNavigationHierarchy[u - 1];
	numUIsOpen = u;
	deluge::gui::ui::send_engine_decisions();

	uiTimerManager.unsetTimer(TimerName::UI_SPECIFIC);
	PadLEDs::reassessGreyout();
	newUI->focusRegained();
	renderUIsForOled();

	bool redrawMainPadsOrig = redrawMainPads;
	bool redrawSidebarOrig = redrawSidebar;

	for (u = numUIsOpen - 1; u >= 0; u--) {
		if (!redrawMainPads && !redrawSidebar) {
			break;
		}

		UI* thisUI = uiNavigationHierarchy[u];
		if (redrawMainPads) {
			redrawMainPads = !thisUI->renderMainPads(0xFFFFFFFF, PadLEDs::image, PadLEDs::occupancyMask);
		}
		if (redrawSidebar) {
			redrawSidebar = !thisUI->renderSidebar(0xFFFFFFFF, PadLEDs::image, PadLEDs::occupancyMask);
		}
	}

	if (redrawMainPadsOrig) {
		PadLEDs::sendOutMainPadColours();
	}
	if (redrawSidebarOrig) {
		PadLEDs::sendOutSidebarColours();
	}
}

bool openUI(UI* newUI) {
	newUI = newUI->getUI();
	UI* oldUI = getCurrentUI();
	uiNavigationHierarchy[numUIsOpen] = newUI;
	numUIsOpen++;
	deluge::gui::ui::send_engine_decisions();

	uiTimerManager.unsetTimer(TimerName::UI_SPECIFIC);
	PadLEDs::reassessGreyout();
	bool success = newUI->opened();

	if (!success) {
		numUIsOpen--;
		deluge::gui::ui::send_engine_decisions();
		PadLEDs::reassessGreyout();
		oldUI->focusRegained(); // Or maybe we should instead let the caller deal with this failure, and call this if
		                        // they wish?
	}
	renderUIsForOled();
	return success;
}

void refreshTripletsLed(UI& ui) {
	RootUI* const root = getRootUI();
	if (&ui == root && deluge::gui::ui::rootIsTimelineView()) {
		indicator_leds::setLedState(IndicatorLED::TRIPLETS,
		                            root->supportsTriplets() && currentSong->persistentView.tripletsOn);
	}
}

bool isUIOpen(UI* ui) {
	for (int32_t u = 0; u < numUIsOpen; u++) {
		if (uiNavigationHierarchy[u] == ui) {
			return true;
		}
	}
	return false;
}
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
	numUIsOpen = 0;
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

void renderingNeededRegardlessOfUI(uint32_t whichMainRows, uint32_t whichSideRows) {
	whichMainRowsNeedRendering |= whichMainRows;
	whichSideRowsNeedRendering |= whichSideRows;
}

void uiNeedsRendering(UI* ui, uint32_t whichMainRows, uint32_t whichSideRows) {

	// We might be in the middle of an audio routine or something, so just see whether the selected bit of the UI is
	// visible

	for (int32_t u = numUIsOpen - 1; u >= 0; u--) {
		UI* thisUI = uiNavigationHierarchy[u];
		if (ui == thisUI) {
			whichMainRowsNeedRendering |= whichMainRows;
			whichSideRowsNeedRendering |= whichSideRows;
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

void doAnyPendingGridRendering() {

	if (!whichMainRowsNeedRendering && !whichSideRowsNeedRendering && !whichMainRowsNeedRefinement) {
		return;
	}

	bool horizontalScroll = currentUIMode == UI_MODE_HORIZONTAL_SCROLL;
	if (currentUIMode == UI_MODE_HORIZONTAL_ZOOM) {
		return;
	}
	// Make a local copy of our instructions
	// A timeline scroll animates only the main pads; the stationary sidebar must
	// still render clip-launch flashes. Leave main-pad redraws pending until it ends.
	uint32_t mainRowsNow = horizontalScroll ? 0 : (whichMainRowsNeedRendering | whichMainRowsNeedRefinement);
	uint32_t sideRowsNow = whichSideRowsNeedRendering;

	// Clear only the requests being handled, so renders can enqueue more work.
	whichMainRowsNeedRendering &= ~mainRowsNow;
	whichMainRowsNeedRefinement &= ~mainRowsNow;
	whichSideRowsNeedRendering = 0;
	if (!mainRowsNow && !sideRowsNow) {
		return; // a timeline scroll holds the main pads, and the sidebar asked for nothing
	}

	const auto profiled = deluge::profile::ui::span("grid"_f);
	for (int32_t u = numUIsOpen - 1; u >= 0; u--) {

		if (!mainRowsNow && !sideRowsNow) {
			break;
		}

		UI* thisUI = uiNavigationHierarchy[u];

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
		int32_t u = numUIsOpen - 1;
		while ((u > 0) && uiNavigationHierarchy[u]->oledShowsUIUnderneath) {
			u--;
		}

		OLED::clearMainImage();
		u = std::max<int32_t>(u, 0);
		for (; u < numUIsOpen; u++) {
			OLED::stopScrollingAnimation();
			uiNavigationHierarchy[u]->renderOLED(deluge::hid::display::OLED::main);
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

UiModeWord currentUIMode;

bool isUIModeActive(uint32_t uiMode) {
	if (uiMode > EXCLUSIVE_UI_MODES_MASK) {
		return (currentUIMode & uiMode);
	}
	else {
		uint32_t exclusivesOnly = currentUIMode & EXCLUSIVE_UI_MODES_MASK;
		return (exclusivesOnly == uiMode);
	}
}

bool isUIModeActiveExclusively(uint32_t uiMode) {
	return (currentUIMode == uiMode);
}

const uint32_t selectEncoderUIModes[] = {UI_MODE_HOLDING_AFFECT_ENTIRE_IN_SOUND_EDITOR, UI_MODE_NOTES_PRESSED,
                                         UI_MODE_AUDITIONING, UI_MODE_STUTTERING, 0};

bool rootUIRefusesRecordToggle() {
	const RootUI* const root = getRootUI();
	return root != nullptr && root->refuses_record_toggle();
}

// Checks that all of the currently active UI modes are within the list of modes provided. As well as making things
// tidy, the main point of this is to still return true when more than one of the modes on the list provided is active.
// Terminate the list with a 0.
bool isUIModeWithinRange(const uint32_t* modes) {
	uint32_t exclusivesOnly = currentUIMode & EXCLUSIVE_UI_MODES_MASK;
	uint32_t nonExclusivesOnly = currentUIMode & ~EXCLUSIVE_UI_MODES_MASK;
	while (*modes) {
		// If looking at an exclusive mode...
		if (*modes <= EXCLUSIVE_UI_MODES_MASK) {
			if (*modes == exclusivesOnly) {
				exclusivesOnly = 0;
			}
		}

		// Or if looking at a non-exclusive mode...
		else {
			nonExclusivesOnly &= ~*modes;
		}
		modes++;
	}

	return (!exclusivesOnly && !nonExclusivesOnly);
}

bool isNoUIModeActive() {
	return !currentUIMode;
}

// You can safely call this even if you don't know whether said UI mode is active.
void exitUIMode(uint32_t uiMode) {
	if (uiMode > EXCLUSIVE_UI_MODES_MASK) {
		currentUIMode = currentUIMode & ~uiMode;
	}
	else {
		if ((currentUIMode & EXCLUSIVE_UI_MODES_MASK) == uiMode) {
			currentUIMode = currentUIMode & ~EXCLUSIVE_UI_MODES_MASK;
		}
	}
}

void enterUIMode(uint32_t uiMode) {
	if (uiMode > EXCLUSIVE_UI_MODES_MASK) {
		currentUIMode |= uiMode;
	}
	else {
		currentUIMode = (currentUIMode & ~EXCLUSIVE_UI_MODES_MASK) | uiMode;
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
