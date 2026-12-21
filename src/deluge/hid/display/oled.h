/*
 * Copyright © 2020-2023 Synthstrom Audible Limited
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

#include "base/error.h"
#include "board_config.h"
#include "gui/l10n/language.h"
#include "libdeluge/tier.h"
import std.compat;
#ifdef __cplusplus
#include "display.h"
#include "oled_canvas/canvas.h"

import deluge.ui.gfx.oled.canvas;
import deluge.ui.gfx.oled.icons;

#define OLED_LOG_TIMING (0 && ENABLE_TEXT_OUTPUT)

#if OLED_LOG_TIMING
#include "hid/hid_log.h"

using namespace deluge::site::literals;
#endif

namespace deluge::hid::display {

class OLED : public Display {
public:
	OLED() { l10n::chosenLanguage = &l10n::built_in::english; }

	/// Clear the canvas currently being used as the main image.
	///
	/// This also stops any active scrolling and blinking animations.
	///
	/// Marks the OLED as dirty, so you don't need to do that later yourself.
	static void clearMainImage();

	/// Changes whenever the main image is cleared, invalidating cached view content.
	static uint32_t getMainImageGeneration() { return mainImageGeneration; }

	static void setupBlink(int32_t minX, int32_t width, int32_t minY, int32_t maxY, bool shouldBlinkImmediately);
	static void stopBlink();

	static void sendMainImage();

	static void setupPopup(PopupType type, int32_t width, int32_t height, std::optional<int32_t> startX = std::nullopt,
	                       std::optional<int32_t> startY = std::nullopt);
	static void removePopup();
	static void popupText(char const* text, bool persistent = false, PopupType type = PopupType::GENERAL);
	static bool isPopupPresent();
	static bool isPopupPresentOfType(PopupType type = PopupType::GENERAL);
	static bool isPermanentPopupPresent();

	/// @return True while the working/loading animation is being shown.
	static bool isWorkingAnimationPresent();
	/// @return How many times the working animation has been raised: a raiser that remembers it can tell, before it
	///         takes the one animation down, whether another has raised it since.
	static uint32_t workingAnimationRaises();

	static void displayWorkingAnimation(char const* word);

	static int32_t setupConsole(int32_t height);
	static void drawConsoleTopLine();

	static void stopScrollingAnimation();
	static void setupSideScroller(int32_t index, std::string_view text, int32_t startX, int32_t endX, int32_t startY,
	                              int32_t endY, int32_t textSpacingX, int32_t textSizeY, bool doHighlight);
	static void drawPermanentPopupLookingText(char const* text);

	/// Call this after doing any rendering work so the next trip through the UI rendering loop actually sends the image
	/// via \ref sendMainImage.
	static void markChanged() {
#if OLED_LOG_TIMING
		if (!needsSending) {
			deluge::hid::hid_log::debug("Fresh dirty mark"_f);
		}
#endif
		needsSending = true;
	}

	void consoleTimerEvent();
	static void scrollingAndBlinkingTimerEvent();

	static oled_canvas::Canvas main;
	static oled_canvas::Canvas popup;
	static oled_canvas::Canvas console;

	// pointer to one of the three above (the one currently displayed)
	static uint8_t (*oledCurrentImage)[OLED_MAIN_WIDTH_PIXELS];

	static const uint8_t folderIcon[];
	static const uint8_t waveIcon[];
	static const uint8_t songIcon[];
	static const uint8_t synthIcon[];
	static const uint8_t kitIcon[];
	static const uint8_t midiIcon[];
	static const uint8_t midiIconPt2[];
	static const uint8_t downArrowIcon[];
	/// A song saved as JSON beside its older XML save, in the browser. Five columns wide.
	static const uint8_t upgradedIcon[];
	static const uint8_t rightArrowIcon[];
	static const uint8_t lockIcon[];
	static const uint8_t checkedBoxIcon[];
	static const uint8_t uncheckedBoxIcon[];
	static const uint8_t submenuArrowIcon[];
	static const uint8_t submenuArrowIconBold[];
	static const uint8_t metronomeIcon[];
	static inline const Icon& sineIcon = deluge::ui::gfx::oled::icons::sine;
	static inline const Icon& squareIcon = deluge::ui::gfx::oled::icons::square;
	static inline const Icon& sawIcon = deluge::ui::gfx::oled::icons::saw;
	static inline const Icon& triangleIcon = deluge::ui::gfx::oled::icons::triangle;
	static inline const Icon& sampleHoldIcon = deluge::ui::gfx::oled::icons::sample_hold;
	static inline const Icon& randomWalkIcon = deluge::ui::gfx::oled::icons::random_walk;
	static inline const Icon& warblerIcon = deluge::ui::gfx::oled::icons::warbler;
	static inline const Icon& syncTypeEvenIcon = deluge::ui::gfx::oled::icons::sync_type_even;
	static inline const Icon& syncTypeDottedIcon = deluge::ui::gfx::oled::icons::sync_type_dotted;
	static inline const Icon& syncTypeTripletsIcon = deluge::ui::gfx::oled::icons::sync_type_triplets;
	static inline const Icon& switcherIconOff = deluge::ui::gfx::oled::icons::switcher_off;
	static inline const Icon& switcherIconOn = deluge::ui::gfx::oled::icons::switcher_on;
	static inline const Icon& arpModeIconUp = deluge::ui::gfx::oled::icons::arp_mode_up;
	static inline const Icon& arpModeIconUpDown = deluge::ui::gfx::oled::icons::arp_mode_up_down;
	static inline const Icon& arpModeIconWalk = deluge::ui::gfx::oled::icons::arp_mode_walk;
	static inline const Icon& arpModeIconCustom = deluge::ui::gfx::oled::icons::arp_mode_custom;
	static inline const Icon& lockedIconBig = deluge::ui::gfx::oled::icons::locked_big;
	static inline const Icon& unlockedIconBig = deluge::ui::gfx::oled::icons::unlocked_big;
	static inline const Icon& diceIcon = deluge::ui::gfx::oled::icons::dice;
	static inline const Icon& directionIcon = deluge::ui::gfx::oled::icons::direction;
	static inline const Icon& knobArcIcon = deluge::ui::gfx::oled::icons::knob_arc;
	static inline const Icon& infinityIcon = deluge::ui::gfx::oled::icons::infinity;
	static inline const Icon& sampleIcon = deluge::ui::gfx::oled::icons::sample;
	static inline const Icon& wavetableIcon = deluge::ui::gfx::oled::icons::wavetable;
	static inline const Icon& inputIcon = deluge::ui::gfx::oled::icons::input;
	static inline const Icon& micIcon = deluge::ui::gfx::oled::icons::mic;
	static inline const Icon& folderIconBig = deluge::ui::gfx::oled::icons::folder_big;
	static inline const Icon& loopPointIcon = deluge::ui::gfx::oled::icons::loop_point;
	static inline const Icon& sampleModeCutIcon = deluge::ui::gfx::oled::icons::sample_mode_cut;
	static inline const Icon& sampleModeOnceIcon = deluge::ui::gfx::oled::icons::sample_mode_once;
	static inline const Icon& sampleModeLoopIcon = deluge::ui::gfx::oled::icons::sample_mode_loop;
	static inline const Icon& sampleModeStretchIcon = deluge::ui::gfx::oled::icons::sample_mode_stretch;
	static inline const Icon& keyboardIcon = deluge::ui::gfx::oled::icons::keyboard;
	static inline const Icon& crossedOutKeyboardIcon = deluge::ui::gfx::oled::icons::crossed_out_keyboard;

	void removeWorkingAnimation() override;
	void timerRoutine() override;
	void consoleText(char const* text) override;
	void showHalt(std::uint32_t site, std::span<const std::uint8_t> build_id, DelugeTier context) override;

	//************************ Display Interface stuff ***************************/

	constexpr size_t getNumBrowserAndMenuLines() override { return 3; }

	void displayPopup(char const* newText, int8_t numFlashes = 3, bool = false, uint8_t = 255, int32_t = 1,
	                  PopupType type = PopupType::GENERAL) override {
		popupText(newText, !numFlashes, type);
	}

	void popupText(char const* text, PopupType type = PopupType::GENERAL) override { popupText(text, true, type); }
	void popupTextTemporary(char const* text, PopupType type = PopupType::GENERAL) override {
		popupText(text, false, type);
	}

	void cancelPopup() override { removePopup(); }
	void displayError(Error error) override;

	// Loading animations
	void displayLoadingAnimationText(char const* text, bool delayed = false, bool transparent = false) override {
		displayWorkingAnimation(text);
	}
	void removeLoadingAnimation() override { removeWorkingAnimation(); }

	bool hasPopup() override { return isPopupPresent(); }
	bool hasPopupOfType(PopupType type) override { return isPopupPresentOfType(type); }

	// Horizontal menus
	void displayNotification(std::string_view param_title, std::optional<std::string_view> param_value) override;

private:
	static uint32_t mainImageGeneration;
	static bool needsSending;
};

} // namespace deluge::hid::display
#endif
