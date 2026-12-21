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
#include "libdeluge/usb.h"
#include "ui/widgets/core/encoder_acceleration.h"
import std.compat;

import deluge.music.core;

#define PREVIEW_OFF 0
#define PREVIEW_ONLY_WHILE_NOT_PLAYING 1
#define PREVIEW_ON 2

namespace deluge::instruments::classic {
enum class Polarity : uint8_t;
}
namespace FlashStorage {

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

extern deluge::music::ScaleSet defaultDisabledScales;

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

extern deluge::instruments::classic::Polarity defaultPatchCablePolarity;

/// @brief The two shortcut layouts' values of flash byte 60: the pre-3.0 layout and the current one.
inline constexpr uint8_t kShortcutsVersion1 = 0;
inline constexpr uint8_t kShortcutsVersion3 = 1;
/// @brief The shortcut layout, as flash byte 60 stores it: `kShortcutsVersion1` selects the pre-3.0 layout and any
///        other value the current one. The ported shortcut tables select on it through the device's
///        `pads/shortcutsVersion` row (`ui::scenes::menu::shortcuts_version`).
extern uint8_t shortcutsVersion;

/// @brief How a playhead shows on the pads, as flash byte 36 stores it: a `project::FlashCursor` value (FAST 0, OFF 1,
///        SLOW 2). The scenes read it through the device port's `pads/playCursor` row; the pad driver reads it to
///        flash the tick squares.
extern uint8_t flashCursor;

/// @brief Which of the six pad-colour settings a `padColours` entry holds.
///
/// The order is the COLOURS page's own (`gui/ui/menus.cpp:1248-1253`, `colourMenu`), which is also
/// the order `readSettings`/`writeSettings` lay the first four out in flash (bytes 74..77, plus 165
/// and 166 for FILL and ONCE -- see `flash_storage.cpp`).
enum PadColourSlot : uint8_t {
	PAD_COLOUR_ACTIVE,
	PAD_COLOUR_STOPPED,
	PAD_COLOUR_MUTED,
	PAD_COLOUR_SOLOED,
	PAD_COLOUR_FILL,
	PAD_COLOUR_ONCE,
	NUM_PAD_COLOUR_SLOTS,
};

/// @brief The six pad colours, each one a `deluge::gui::menu_item::Colour::Option`.
///
/// These used to live one-per-object as `menu_item::Colour::value`, a public member of the legacy
/// menu item itself (`gui/menu_item/colour.h`). They are settings, not menu state -- `readSettings`
/// and `writeSettings` have always persisted them and `Song::setupDefault`-adjacent code has always
/// read them -- and a member of a `gui/` class is unreachable from the layers that are not allowed
/// to name `gui/` at all (`src/ui/scenes`, whose COLOURS page edits exactly these six bytes). So the
/// bytes live here and `menu_item::Colour::value` is a reference onto one of them. The colour a byte
/// paints is `deluge::gui::padColourRGB` (`gui/colour/pad_colour.h`).
extern uint8_t padColours[NUM_PAD_COLOUR_SLOTS];

/// @brief Which of the three default `{lower, upper}` range settings a `defaultRanges` entry holds.
///
/// The order is `soundEditorRootMenuSettings`' own DEFAULTS page (`menus.cpp`),
/// which is also the order `readSettings`/`writeSettings` lay them out in flash (bytes 53..58).
enum DefaultRangeSlot : uint8_t {
	DEFAULT_RANGE_TEMPO,
	DEFAULT_RANGE_SWING_AMOUNT,
	DEFAULT_RANGE_KEY,
	NUM_DEFAULT_RANGE_SLOTS,
};

/// @brief One default setting that is a *range* rather than a value: a low and a high bound, from
///        which `Song::setupDefault` draws a random starting point (`Song::setupDefault`).
struct DefaultRange {
	int32_t lower;
	int32_t upper;
};

/// @brief The three default ranges: tempo, swing amount and key.
///
/// They are settings, not menu state: `readSettings`/`writeSettings` persist them (bytes 53..58) and
/// `drawDefaultRange` reads them. A member of a `gui/` class is unreachable from a layer that may not
/// name `gui/` (`src/ui/scenes`, whose DEFAULTS page edits exactly these six values), so the values live
/// here and `IntegerRange`/`KeyRange`'s `lower`/`upper` are references onto one of these slots.
extern DefaultRange defaultRanges[NUM_DEFAULT_RANGE_SLOTS];

/// @brief A random value in default range @p slot, as `Song::setupDefault` draws a new song's tempo, swing and key:
///        `lower` when the bounds are equal (taking no random number), else `lower + random(upper - lower)`, the key's
///        span taken across the octave's wrap and the result left unreduced, as `main` leaves it. Seed first
///        (`seedRandom`).
int32_t drawDefaultRange(DefaultRangeSlot slot);

/// Whether the Deluge offers USB audio to a computer, alongside USB MIDI. Read when USB starts up as a peripheral, at
/// power-on - changing it takes effect after a restart
extern bool usbAudioEnabled;

/// What the USB port is for: Auto (host first, then the computer's if nothing connects), Computer or Devices. Passed to
/// the USB start at power-on, and applied at once when the setting changes.
extern DelugeUsbRole usbRole;

/// main's encoder acceleration caps, in hundredths of a step per encoder edge (main #5391). Read and written at main's
/// bytes so a sector main saved keeps them; next has no setting for them yet and its curves use the defaults.
inline constexpr uint16_t kMinEncoderMultiplier = 100;
inline constexpr uint16_t kMaxGoldEncoderMultiplier = 300;
inline constexpr uint16_t kMaxBlackEncoderMultiplier = 500;
inline constexpr uint16_t kDefaultGoldEncoderMultiplier =
    deluge::ui::widgets::core::kGoldEncoderAcceleration.max_multiplier * 100;
inline constexpr uint16_t kDefaultBlackEncoderMultiplier =
    deluge::ui::widgets::core::kHorizontalMenuAcceleration.max_multiplier * 100;
extern uint16_t gold_encoder_multiplier;
extern uint16_t black_encoder_multiplier;

void readSettings();
void writeSettings();
void resetSettings();
void factoryReset(bool showPopup = true);
void resetAutomationSettings();

/// True when readSettings() recovered MIDI-follow settings from a pre-c1.3 save, where they lived in flash. While this
/// holds, the MIDI settings' first load imports them into a card with no SETTINGS/MIDI/Follow.json and saves them
/// (deluge::midi::settings::load).
bool areLegacyMidiFollowSettingsPending();

/// Called by the MIDI settings' save once the recovered settings have actually reached the card.
void clearLegacyMidiFollowSettingsPending();

} // namespace FlashStorage
