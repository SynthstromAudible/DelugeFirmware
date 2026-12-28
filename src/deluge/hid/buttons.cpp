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

#include "hid/buttons.h"
#include "board_config.h"
#include "definitions_cxx.hpp"
#include "hid/button.h"
#include "hid/hid_log.h" // IWYU pragma: keep — the ENABLE_MATRIX_DEBUG lines log on its channel
#include "libdeluge/control_surface.h"
#include "model/settings/runtime_feature_settings.h"
#include "processing/engines/audio_engine.h"
#include "storage/flash_storage.h"
#include "storage/load/song_loader.h"
import std.compat;

#if ENABLE_MATRIX_DEBUG
using namespace deluge::log::literals;
#endif

using deluge::storage::load::songLoader;

namespace Buttons {

/**
 * AudioEngine::audioSampleTimer value at which the shift button was pressed. Used to distinguish between short and
 * long shift presses, for sticky keys.
 */
uint32_t timeShiftButtonPressed;

/**
 * Whether or not the shift button is currently depressed (either physically or because a sticky shift has occured)
 */
bool shiftCurrentlyPressed = false;
/**
 * Whether shift should be left on during the release
 */
bool shiftCurrentlyStuck = false;
/**
 * Set when shift's state changes; the input job lights the shift LED from it once it has drained its queue.
 */
bool shiftHasChangedSinceLastCheck;
/**
 * Flag that represents whether another button was pressed while shift was held, and therefore we should ignore the
 * release of the shift for the purposes of toggling sticky shift.
 */
bool considerShiftReleaseForSticky;

bool buttonStates[NUM_BUTTON_COLS + 1][NUM_BUTTON_ROWS]; // The extra col is for "fake" buttons

void commandToggleShift(bool on) {
	if (on) {
		timeShiftButtonPressed = AudioEngine::audioSampleTimer;

		// Shift should always be active when the button is physically pressed.
		shiftCurrentlyPressed = true;
		// The next release has a chance of activating sticky keys
		considerShiftReleaseForSticky = true;
		// Shift has changed, make sure we notify.
		shiftHasChangedSinceLastCheck = true;
	}
	else {
		uint32_t releaseTime = AudioEngine::audioSampleTimer;
		if (runtimeFeatureSettings.get(RuntimeFeatureSettingType::ShiftIsSticky) == RuntimeFeatureStateToggle::On) {
			uint32_t delta = releaseTime - timeShiftButtonPressed;
			if (delta > std::numeric_limits<uint32_t>::max() / 2) {
				// the audio sample timer has overflowed, the actual delta is time from the button down being
				// recorded -> overflow point + 0 -> current time.
				//
				// This logic technically breaks if the counter overflows more than once between shift down and up
				// but that would require the user to hold down shift for 2**32 / 44100 = 97391 seconds or about
				// 1.13 days. I think it's OK if we don't handle that.
				delta = std::numeric_limits<uint32_t>::max() - timeShiftButtonPressed;
				delta += releaseTime;
			}
			// We got a short press, maybe enable sticky keys
			// 5th of a second
			if (delta < FlashStorage::holdTime) {
				// unstick shift if another button was pressed while shift was held, or we were already stuck and
				// this short press is to get us unstuck.
				shiftCurrentlyStuck = considerShiftReleaseForSticky && !shiftCurrentlyStuck;
			}
		}

		// As long as shift isn't currently stuck (i.e. we just had a short press that enabled sticky keys), clear
		// the shift pressed flag on release.
		if (!shiftCurrentlyStuck) {
			shiftCurrentlyPressed = false;
			shiftHasChangedSinceLastCheck = true;
		}
	}
}

bool isButtonPressed(deluge::hid::Button b) {
	auto xy = deluge::hid::button::toXY(b);
	return buttonStates[xy.x][xy.y];
}

bool isAnyOfButtonsPressed(std::initializer_list<deluge::hid::Button> buttons) {
	for (const auto button : buttons) {
		if (isButtonPressed(button)) {
			return true;
		}
	}
	return false;
}

bool isShiftButtonPressed() {
	return shiftCurrentlyPressed;
}

bool isShiftStuck() {
	return shiftCurrentlyStuck;
}

void clearShiftSticky() {
	shiftCurrentlyStuck = false;
	shiftCurrentlyPressed = false;
	shiftHasChangedSinceLastCheck = true;
}

bool shiftHasChanged() {
	bool toReturn = shiftHasChangedSinceLastCheck;
	shiftHasChangedSinceLastCheck = false;
	return toReturn;
}

void noteBoardEvent(const DelugeInputEvent& ev) {
	switch (ev.kind) {
	case DELUGE_EVENT_BUTTON: {
		const bool on = ev.value != 0;
		if (ev.x >= NUM_BUTTON_COLS || ev.y >= NUM_BUTTON_ROWS) {
			return;
		}
		buttonStates[ev.x][ev.y] = on;
		if (on) {
			considerShiftReleaseForSticky = false;
		}
		if (deluge::hid::button::fromXY(ev.x, ev.y) == deluge::hid::button::SHIFT) {
			commandToggleShift(on);
		}
		break;
	}
	case DELUGE_EVENT_PAD:
		if (ev.value != 0) {
			ignoreCurrentShiftForSticky();
		}
		break;
	case DELUGE_EVENT_NO_PRESSES:
		for (int32_t x = 0; x < NUM_BUTTON_COLS; x++) {
			for (int32_t y = 0; y < NUM_BUTTON_ROWS; y++) {
				if (buttonStates[x][y]) {
					noteBoardEvent(
					    DelugeInputEvent{DELUGE_EVENT_BUTTON, static_cast<uint8_t>(x), static_cast<uint8_t>(y), 0});
				}
			}
		}
		break;
	default:
		break;
	}
}

void ignoreCurrentShiftForSticky() {
	considerShiftReleaseForSticky = false;
}

const char* getButtonName(uint8_t button) {
	switch (button) {
	case deluge::hid::button::KnownButtons::AFFECT_ENTIRE:
		return "AFFECT_ENTIRE";
	case deluge::hid::button::KnownButtons::SESSION_VIEW:
		return "SESSION_VIEW";
	case deluge::hid::button::KnownButtons::CLIP_VIEW:
		return "CLIP_VIEW";
	case deluge::hid::button::KnownButtons::SYNTH:
		return "SYNTH";
	case deluge::hid::button::KnownButtons::KIT:
		return "KIT";
	case deluge::hid::button::KnownButtons::MIDI:
		return "MIDI";
	case deluge::hid::button::KnownButtons::CV:
		return "CV";
	case deluge::hid::button::KnownButtons::KEYBOARD:
		return "KEYBOARD";
	case deluge::hid::button::KnownButtons::SCALE_MODE:
		return "SCALE_MODE";
	case deluge::hid::button::KnownButtons::CROSS_SCREEN_EDIT:
		return "CROSS_SCREEN_EDIT";
	case deluge::hid::button::KnownButtons::BACK:
		return "BACK";
	case deluge::hid::button::KnownButtons::LOAD:
		return "LOAD";
	case deluge::hid::button::KnownButtons::SAVE:
		return "SAVE";
	case deluge::hid::button::KnownButtons::LEARN:
		return "LEARN";
	case deluge::hid::button::KnownButtons::TAP_TEMPO:
		return "TAP_TEMPO";
	case deluge::hid::button::KnownButtons::SYNC_SCALING:
		return "SYNC_SCALING";
	case deluge::hid::button::KnownButtons::TRIPLETS:
		return "TRIPLETS";
	case deluge::hid::button::KnownButtons::PLAY:
		return "PLAY";
	case deluge::hid::button::KnownButtons::RECORD:
		return "RECORD";
	case deluge::hid::button::KnownButtons::SHIFT:
		return "SHIFT";
	case deluge::hid::button::KnownButtons::MOD7:
		return "MOD7";
	case deluge::hid::button::KnownButtons::X_ENC:
		return "X_ENC";
	case deluge::hid::button::KnownButtons::Y_ENC:
		return "Y_ENC";
	case deluge::hid::button::KnownButtons::MOD_ENCODER_0:
		return "MOD_ENCODER_0";
	case deluge::hid::button::KnownButtons::MOD_ENCODER_1:
		return "MOD_ENCODER_1";
	case deluge::hid::button::KnownButtons::SELECT_ENC:
		return "SELECT_ENC";
	case deluge::hid::button::KnownButtons::TEMPO_ENC:
		return "TEMPO_ENC";
	default:
		return "UNKNOWN_BUTTON";
	}
}

} // namespace Buttons
