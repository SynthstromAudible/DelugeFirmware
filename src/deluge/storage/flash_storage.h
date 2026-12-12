/*
 * Copyright © 2015-2023 Synthstrom Audible Limited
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

#include "definitions_cxx.hpp"
#include "hid/encoder_acceleration.h"
#include "model/scale/preset_scales.h"
#include <bitset>
#include <cstdint>
#include <span>

#define PREVIEW_OFF 0
#define PREVIEW_ONLY_WHILE_NOT_PLAYING 1
#define PREVIEW_ON 2

enum class Polarity : uint8_t;
namespace deluge::usb_audio {
enum class Mode : uint8_t;
}
namespace FlashStorage {

// Acceleration caps in hundredths of a step per encoder edge.
inline constexpr uint16_t kMinEncoderMultiplier = 100;
inline constexpr uint16_t kMaxGoldEncoderMultiplier = 300;
inline constexpr uint16_t kMaxBlackEncoderMultiplier = 500;
inline constexpr uint16_t kDefaultGoldEncoderMultiplier =
    deluge::hid::encoders::kGoldEncoderAcceleration.max_multiplier * 100;
inline constexpr uint16_t kDefaultBlackEncoderMultiplier =
    deluge::hid::encoders::kHorizontalMenuAcceleration.max_multiplier * 100;
inline constinit uint16_t gold_encoder_multiplier = kDefaultGoldEncoderMultiplier;
inline constinit uint16_t black_encoder_multiplier = kDefaultBlackEncoderMultiplier;

extern uint8_t defaultScale;
extern bool audioClipRecordMargins;
extern KeyboardLayout keyboardLayout;
extern uint8_t
    recordQuantizeLevel; // Assumes insideWorldTickMagnitude==1, which is not default anymore, so adjust accordingly
extern uint8_t sampleBrowserPreviewMode;
extern uint8_t defaultVelocity;
extern int8_t defaultMagnitude;
extern bool settingsBeenRead;
extern uint8_t defaultBendRange[2];

extern SessionLayoutType defaultSessionLayout;
extern KeyboardLayoutType defaultKeyboardLayout;

extern bool keyboardFunctionsVelocityGlide;
extern bool keyboardFunctionsModwheelGlide;

extern FavouritesDefaultLayout defaultFavouritesLayout;

extern bool gridEmptyPadsUnarm;
extern bool gridEmptyPadsCreateRec;
extern bool gridAllowGreenSelection;
extern GridDefaultActiveMode defaultGridActiveMode;

extern uint8_t defaultMetronomeVolume;

extern bool automationInterpolate;
extern bool automationClear;
extern bool automationShift;
extern bool automationNudgeNote;
extern bool automationDisableAuditionPadShortcuts;

extern StartupSongMode defaultStartupSongMode;
extern uint8_t defaultPadBrightness;
extern SampleRepeatMode defaultSliceMode;
extern bool highCPUUsageIndicator;
extern uint8_t defaultHoldTime;
extern int32_t holdTime;

extern uint8_t defaultSwingInterval;

extern std::bitset<NUM_PRESET_SCALES> defaultDisabledPresetScales;

extern bool accessibilityShortcuts;
extern MenuHighlighting accessibilityMenuHighlighting;

extern OutputType defaultNewClipType;
extern bool defaultUseLastClipType;
/// What the screensaver shows, or OFF to disable it entirely.
extern ScreensaverMode screensaverMode;
/// Minutes without physical input before the screensaver appears, kMinScreensaverTimeoutMinutes to
/// kMaxScreensaverTimeoutMinutes.
extern uint8_t screensaverTimeoutMinutes;

extern ThresholdRecordingMode defaultThresholdRecordingMode;

extern Polarity defaultPatchCablePolarity;

/// Whether the Deluge offers USB audio to a computer, alongside USB MIDI, and in which configuration. Read when USB
/// starts up as a peripheral, at power-on - changing it takes effect after a restart
extern deluge::usb_audio::Mode usbAudioMode;

void readSettings();
void writeSettings();
void resetSettings();
void factoryReset(bool showPopup = true);
void resetAutomationSettings();

/// True when readSettings() recovered MIDI-follow settings from a pre-c1.3 save, where they lived in flash rather
/// than in SETTINGS/MIDIFollow.XML. While this holds, the recovered values take precedence over the <settings> block
/// of any MIDIFollow.XML on the card, and MidiFollow::readDefaultsFromFile() is responsible for persisting them.
bool areLegacyMidiFollowSettingsPending();

/// Called by MidiFollow::readDefaultsFromFile() once the recovered settings have actually reached the card.
void clearLegacyMidiFollowSettingsPending();

} // namespace FlashStorage
