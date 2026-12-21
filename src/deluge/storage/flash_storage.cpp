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

#include "storage/flash_storage.h"
#include "board_config.h"
#include "definitions_cxx.hpp"
#include "gui/colour/pad_colour.h"
#include "gui/l10n/strings.h" // IWYU pragma: keep — it names String enumerators; notify.h declares the enum opaquely
#include "hid/display/oled_canvas/canvas.h"
#include "hid/led/pad_leds.h"
#include "io/midi/midi_device_manager.h"
#include "io/midi/midi_engine.h"
#include "io/midi/midi_transpose.h"
#include "io/usb/usb_audio.h"
#include "libdeluge/flash.h"
#include "libdeluge/usb.h"
#include "modulation/sync.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/engines/cv_engine.h"
#include "processing/metronome/metronome.h"
#include "serialization/firmware_version.h"
#include "serialization/release_version.h"
#include "storage/settings_log.h"
#include "util/functions.h"
#include "util/misc.h"
#include "util/notify.h"

#include <modulation/patch/patch_cable.h>

import std.compat;
import deluge.base.log;

import deluge.music.core;

using namespace deluge;

namespace FlashStorage {

// Static declarations
static bool areAutomationSettingsValid(std::span<uint8_t> buffer);
static bool areLegacyMidiFollowSettingsValid(std::span<uint8_t> buffer);

/// NONE in the legacy {A, B, C, NONE} numbering of the feedback channel type stored at byte 131.
constexpr uint8_t kLegacyMidiFollowChannelTypeNone = 3;

/// First community release to store MIDI-follow settings at bytes 126-145. c1.0.x put unrelated settings there
/// (see PR #843, which shuffled the block), so migrating from anything older reads garbage.
constexpr FirmwareVersion kFirstVersionWithLegacyMidiFollowBlock = FirmwareVersion::community({1, 1, 0});

/// First community release to keep MIDI-follow settings in SETTINGS/MIDIFollow.XML instead of flash (PR #4526).
constexpr FirmwareVersion kFirstVersionWithMidiFollowXML = FirmwareVersion::community({1, 3, 0});

static bool legacyMidiFollowSettingsPending = false;

bool areLegacyMidiFollowSettingsPending() {
	return legacyMidiFollowSettingsPending;
}

void clearLegacyMidiFollowSettingsPending() {
	legacyMidiFollowSettingsPending = false;
}

enum Entries {
	FIRMWARE_TYPE = 0,
	VERSION_MAJOR = 1,
	VERSION_MINOR = 2,
	VERSION_PATCH = 3,

	CV_MODE = 10,
	CV_VOLTS_PER_OCTAVE = 12,
	CV_TRANSPOSE = 14,
	CV_CENTS = 18,

	GATE_TYPE = 22,
};

/* Settings as stored in flash memory, byte by byte:

0: CurrentFirmware version; 0 if before V1.3.1; 0xFF if blank flash chip
1: (cancelled) RAM size. 0=32MB. 1=64MB
2: RAM size. 0=64MB. 1=32MB

10 - 12: CV mode (no longer used - next thing is, instead)
12 - 14: CV volts per octave (0 means use Hz per volt instead)
14 - 18: CV transpose
18 - 22: CV cents
22 - 30: gate types

30: gate off time
31: analog clock in auto start
32: analog clock in ppqn
33: analog clock out ppqn
34: MIDI out clock enabled
35: tempo magnitude matching enabled
36: cursor flash enabled
37: MIDI thru enabled
38: GlobalMIDICommand::PLAYBACK_RESTART channel + 1
39: GlobalMIDICommand::PLAYBACK_RESTART noteCode + 1
40: GlobalMIDICommand::PLAYBACK_PLAY channel + 1
41: GlobalMIDICommand::PLAYBACK_PLAY noteCode + 1
42: GlobalMIDICommand::PLAYBACK_RECORD channel + 1
43: GlobalMIDICommand::PLAYBACK_RECORD noteCode + 1
44: GlobalMIDICommand::PLAYBACK_TAP channel + 1
45: GlobalMIDICommand::PLAYBACK_TAP noteCode + 1
50: input monitoring mode
51: record quantize - 8
52: MIDI in clock enabled
53: default tempo min
54: default tempo max
55: default swing min
56: default swing max
57: default key min
58: default key max
59: default scale (deprecated, see slot 148)
60: shortcuts version
61: audioClipRecordMargins
62: count-in for recording
63: GlobalMIDICommand::LOOP channel + 1
64: GlobalMIDICommand::LOOP noteCode + 1
65: GlobalMIDICommand::UNDO channel + 1
66: GlobalMIDICommand::UNDO noteCode + 1
67: GlobalMIDICommand::REDO channel + 1
68: GlobalMIDICommand::REDO noteCode + 1
69: keyboard layout
70: GlobalMIDICommand::LOOP_CONTINUOUS_LAYERING channel + 1
71: GlobalMIDICommand::LOOP_CONTINUOUS_LAYERING noteCode + 1
72: sample browser preview mode
73: default velocity
74: "active" colour
75: "stopped" colour
76: "muted" colour
77: "solo" colour
78: default magnitude (resolution)
79: MIDI input device differentiation on/off
80-83: GlobalMIDICommand::PLAYBACK_RESTART				product / vendor ids
84-87: GlobalMIDICommand::PLAY							product / vendor ids
88-91: GlobalMIDICommand::RECORD						product / vendor ids
92-95: GlobalMIDICommand::TAP							product / vendor ids
96-99: GlobalMIDICommand::LOOP							product / vendor ids
100-103: GlobalMIDICommand::LOOP_CONTINUOUS_LAYERING 	product / vendor ids
104-107: GlobalMIDICommand::UNDO						product / vendor ids
108-111: GlobalMIDICommand::REDO						product / vendor ids
112: default MIDI bend range
113: MIDI takeover mode
114: GlobalMIDICommand::FILL channel + 1
115: GlobalMIDICommand::FILL noteCode + 1
116-119: GlobalMIDICommand::FILL product / vendor ids
120: gridAllowGreenSelection
121: defaultGridActiveMode
122: defaultMetronomeVolume
123: defaultSessionLayout
124: defaultKeyboardLayout
125: gridEmptyPadsUnarm

126-145: free as of c1.3, which moved midi follow settings into SETTINGS/MIDIFollow.XML. Held midi follow only
         between c1.1 and c1.2 - c1.0 had an unrelated layout here (see PR #843). Still read (never written) by
         the one-time c1.1/c1.2 migration in readSettings(), so don't reuse these until that goes away:
         126-128 follow channel A/B/C, 129 kit root note, 130 display param, 131 feedback channel type,
         132 feedback automation mode, 133 feedback filter, 134-145 follow device A/B/C references

146: gridEmptyPadsCreateRec
147: midi select kit row on learned note message received
148: default scale (NEW)
149: automationInterpolate;
150: automationClear;
151: automationShift;
152: automationNudgeNote;
153: automationDisableAuditionPadShortcuts;
154: keyboardFunctionsVelocityGlide;
155: keyboardFunctionsModwheelGlide;
156: MIDI Transpose ChannelOrZone
157: MIDI Transpose NoteOrCC
158-161: MIDI Transpose device / vendor ID
162: MIDI Transpose Control method.
163: default Startup Song Mode
164: default pad brightness
165: "fill" colour
166: "once" colour
167: defaultSliceMode - main's fifth mode (4) plays as Stretch here, written back as 4 unless the setting changes

168: free (previously reserved for midi follow)

169: High CPU Usage Indicator
170: default hold time (1-20)
171: default swing interval
172: default disabled scales low byte
173: default disabled scales high byte
174: accessibilityShortcuts
175: accessibilityMenuHighlighting
176: default new clip type
177: use last clip type
178: use threshold recording
179: GlobalMIDICommand::NEXT_SONG channel + 1
180: GlobalMIDICommand::NEXT_SONG noteCode + 1
181-184: GlobalMIDICommand::NEXT_SONG product / vendor ids
185: defaultFavouritesLayout
186: unused (formerly defaultLoopRecordingCommand)
188: always 1 (formerly defaultUseSharps; note names follow the song's key), so older firmware stays on sharps
189: default patch cable polarity
190: GlobalMIDICommand::SHIFT channel + 1
191: GlobalMIDICommand::SHIFT noteCode + 1
192-195: GlobalMIDICommand::SHIFT product / vendor ids
196: screensaver mode
197: screensaver timeout minutes
198: USB audio mode, as main's usb_audio::Mode: 0 stereo, 1 off, 2 multitrack - so a unit that has never saved it (all
     zeros) has USB audio on; next has no multitrack and plays 2 as stereo, writing 2 back unless the setting changes
199: USB input not mixed to outputs (usb_audio::directMonitoring) - stored inverted, so it defaults to on
200: USB audio output source (usb_audio::OutputSource)
201-202: gold encoder acceleration cap in hundredths, little endian (main's; next keeps it, no setting yet)
203-204: black encoder acceleration cap in hundredths, little endian (main's; next keeps it, no setting yet)

Bytes next alone uses are allocated from the top down, out of the way of main's, which grow upwards:
255: USB role (DelugeUsbRole) - 0, an unsaved unit's, is Auto; a value this firmware doesn't know reads as Auto
*/

uint8_t defaultScale;
bool audioClipRecordMargins;
KeyboardLayout keyboardLayout;
uint8_t recordQuantizeLevel; // Assumes insideWorldTickMagnitude==1, which is not default anymore, so adjust accordingly
uint8_t sampleBrowserPreviewMode;
uint8_t defaultVelocity;
int8_t defaultMagnitude;

bool settingsBeenRead; // Whether the settings have been read from the flash chip yet

uint8_t defaultBendRange[2] = {2, 48}; // The 48 isn't editable. And the 2 actually should only apply to non-MPE MIDI,
                                       // because it's editable, whereas for MPE it's meant to always stay at 2.

SessionLayoutType defaultSessionLayout;
KeyboardLayoutType defaultKeyboardLayout;

bool keyboardFunctionsVelocityGlide;
bool keyboardFunctionsModwheelGlide;

FavouritesDefaultLayout defaultFavouritesLayout;

bool gridEmptyPadsUnarm;
bool gridEmptyPadsCreateRec;
bool gridAllowGreenSelection;
GridDefaultActiveMode defaultGridActiveMode;

SampleRepeatMode defaultSliceMode;

uint8_t defaultMetronomeVolume;
uint8_t defaultPadBrightness;

bool automationInterpolate = true;
bool automationClear = true;
bool automationShift = true;
bool automationNudgeNote = true;
bool automationDisableAuditionPadShortcuts = true;

StartupSongMode defaultStartupSongMode;

bool highCPUUsageIndicator;

uint8_t defaultHoldTime;
ScreensaverMode screensaverMode;
uint8_t screensaverTimeoutMinutes;
int32_t holdTime;

uint8_t defaultSwingInterval;

deluge::music::ScaleSet defaultDisabledScales;
// We're storing the scales in a two-byte bitmask in the flash. Current intent is to not
// add any more builtin scales, but put all future scales on the SD card, which
// will have it's own disabled-flags. If we ever add more, we need to spend at least one byte
// more of flash.
static_assert(deluge::music::built_in_scales().size() <= 16);

/// The default-scale code this file's official-firmware import stored for "random" before the codes had a table: the
/// runtime index random then had. A device that imported a random default still holds it in byte 148.
constexpr uint8_t kImportedRandomScaleCode = 17;

bool accessibilityShortcuts = false;
MenuHighlighting accessibilityMenuHighlighting = MenuHighlighting::FULL_INVERSION;

OutputType defaultNewClipType = OutputType::SYNTH;
bool defaultUseLastClipType = true;

ThresholdRecordingMode defaultThresholdRecordingMode = ThresholdRecordingMode::OFF;

Polarity defaultPatchCablePolarity = Polarity::Bipolar;

uint8_t shortcutsVersion = kShortcutsVersion3;

uint8_t flashCursor = FLASH_CURSOR_SLOW;

/// The six pad colours (`flash_storage.h`). Zero-initialised here and given real defaults by
/// `resetSettings`; `gui::menu_item::Colour::value` is a reference onto one of these.
uint8_t padColours[NUM_PAD_COLOUR_SLOTS] = {};
DefaultRange defaultRanges[NUM_DEFAULT_RANGE_SLOTS] = {};

int32_t drawDefaultRange(DefaultRangeSlot slot) {
	const DefaultRange& range = defaultRanges[slot];
	if (range.lower == range.upper) {
		return range.lower;
	}
	int32_t span = range.upper - range.lower;
	if (slot == DEFAULT_RANGE_KEY && span < 0) {
		span += 12;
	}
	return range.lower + random(span);
}

bool usbAudioEnabled = true;
DelugeUsbRole usbRole = DELUGE_USB_ROLE_AUTO;
uint16_t gold_encoder_multiplier = kDefaultGoldEncoderMultiplier;
uint16_t black_encoder_multiplier = kDefaultBlackEncoderMultiplier;

namespace {
/// @brief A byte main wrote with a value next plays as one of its own: written back as main's while the setting still
///        holds what it played as.
struct KeptByte {
	uint8_t stored{0};
	uint8_t played{0};
	bool held{false};

	void keep(uint8_t main_value, uint8_t played_as) { *this = {main_value, played_as, true}; }
	/// @return What to write for a setting now at @p current.
	[[nodiscard]] uint8_t write(uint8_t current) const { return (held && current == played) ? stored : current; }
};

/// Main's fifth slice mode (byte 167), which plays as Stretch here (main #5309).
constexpr uint8_t kMainSliceModeFifth = 4;
/// Main's multitrack USB audio (byte 198), which plays as stereo here (main #5307).
constexpr uint8_t kMainUsbAudioMultitrack = 2;
/// Byte 198 for USB audio off, in main's usb_audio::Mode as in next's inverted flag.
constexpr uint8_t kUsbAudioOff = 1;

KeptByte keptSliceMode;
KeptByte keptUsbAudioMode;
} // namespace

void resetSettings() {

	cvEngine.setCVVoltsPerOctave(0, 100);
	cvEngine.setCVVoltsPerOctave(1, 100);

	cvEngine.setCVTranspose(0, 0, 0);
	cvEngine.setCVTranspose(1, 0, 0);

	for (int32_t i = 0; i < NUM_GATE_CHANNELS; i++) {
		cvEngine.setGateType(i, GateType::V_TRIG);
	}

	cvEngine.minGateOffTime = 10;

	playbackHandler.analogClockInputAutoStart = true;
	playbackHandler.analogInTicksPPQN = 24;
	playbackHandler.analogOutTicksPPQN = 24;
	playbackHandler.midiOutClockEnabled = true;
	playbackHandler.midiInClockEnabled = true;
	playbackHandler.tempoMagnitudeMatchingEnabled = false;

	flashCursor = FLASH_CURSOR_SLOW;

	midiEngine.midiThru = false;
	midiEngine.midiTakeover = MIDITakeoverMode::JUMP;
	midiEngine.midiSelectKitRow = false;

	for (auto& globalMIDICommand : midiEngine.globalMIDICommands) {
		globalMIDICommand.clear();
	}

	AudioEngine::inputMonitoringMode = InputMonitoringMode::SMART;
	recordQuantizeLevel = 8;

	defaultRanges[DEFAULT_RANGE_TEMPO].lower = 120;
	defaultRanges[DEFAULT_RANGE_TEMPO].upper = 120;

	defaultRanges[DEFAULT_RANGE_SWING_AMOUNT].lower = 50;
	defaultRanges[DEFAULT_RANGE_SWING_AMOUNT].upper = 50;

	defaultRanges[DEFAULT_RANGE_KEY].lower = 0;
	defaultRanges[DEFAULT_RANGE_KEY].upper = 0;

	defaultScale = 0;

	shortcutsVersion = kShortcutsVersion3;

	audioClipRecordMargins = true;
	playbackHandler.countInBars = 0;
	keyboardLayout = KeyboardLayout::QWERTY;
	sampleBrowserPreviewMode = PREVIEW_ONLY_WHILE_NOT_PLAYING;

	defaultVelocity = 64;

	padColours[PAD_COLOUR_ACTIVE] = deluge::gui::GREEN; // Green
	padColours[PAD_COLOUR_STOPPED] = deluge::gui::RED;  // Red
	padColours[PAD_COLOUR_MUTED] = deluge::gui::YELLOW; // Yellow
	padColours[PAD_COLOUR_SOLOED] = deluge::gui::BLUE;  // Blue

	padColours[PAD_COLOUR_FILL] = deluge::gui::AMBER;
	padColours[PAD_COLOUR_ONCE] = deluge::gui::MAGENTA;

	defaultMagnitude = 2;

	MIDIDeviceManager::differentiatingInputsByDevice = false;

	defaultBendRange[BEND_RANGE_MAIN] = 2;

	defaultSessionLayout = SessionLayoutType::SessionLayoutTypeRows;
	defaultKeyboardLayout = KeyboardLayoutType::KeyboardLayoutTypeIsomorphic;

	defaultFavouritesLayout = FavouritesDefaultLayoutFavorites;

	gridEmptyPadsUnarm = false;
	gridEmptyPadsCreateRec = false;
	gridAllowGreenSelection = true;
	defaultGridActiveMode = GridDefaultActiveModeSelection;

	defaultMetronomeVolume = kMaxMenuMetronomeVolumeValue;

	resetAutomationSettings();

	defaultStartupSongMode = StartupSongMode::BLANK;

	defaultSliceMode = SampleRepeatMode::Cut;

	highCPUUsageIndicator = false;

	defaultHoldTime = 2;
	holdTime = (defaultHoldTime * kSampleRate) / 20;

	screensaverMode = kDefaultScreensaverMode;
	screensaverTimeoutMinutes = kDefaultScreensaverTimeoutMinutes;

	defaultSwingInterval = 8 - defaultMagnitude; // 16th notes

	defaultDisabledScales = {};

	accessibilityShortcuts = false;
	accessibilityMenuHighlighting = MenuHighlighting::PARTIAL_INVERSION;
	deluge::hid::display::oled_canvas::Canvas::menuHighlightingInverts =
	    (FlashStorage::accessibilityMenuHighlighting != MenuHighlighting::NO_INVERSION);

	defaultNewClipType = OutputType::SYNTH;
	defaultUseLastClipType = true;

	defaultThresholdRecordingMode = ThresholdRecordingMode::OFF;

	usbAudioEnabled = true;
	usb_audio::directMonitoring = true;
	usb_audio::outputSource = usb_audio::OutputSource::MAIN_MIX;
	usbRole = DELUGE_USB_ROLE_AUTO;
	gold_encoder_multiplier = kDefaultGoldEncoderMultiplier;
	black_encoder_multiplier = kDefaultBlackEncoderMultiplier;
	keptSliceMode = {};
	keptUsbAudioMode = {};
}

void factoryReset(bool showPopup) {
	if (showPopup) {
		deluge::base::notify::notice(deluge::l10n::String::STRING_FOR_RESET_FLASH);
	}
	resetSettings();
	writeSettings();
}

void resetAutomationSettings() {
	automationInterpolate = true;
	automationClear = true;
	automationShift = true;
	automationNudgeNote = true;
	automationDisableAuditionPadShortcuts = true;
}

void readSettings() {
	std::span buffer{(uint8_t*)miscStringBuffer, kFilenameBufferSize};
	deluge_flash_read(0, buffer.data(), kFilenameBufferSize);

	settingsBeenRead = true;
	using namespace deluge::log::literals;
	using deluge::storage::settings_log;

	FirmwareVersion::Type firmwareType{buffer[FIRMWARE_TYPE]};

	// If no settings were previously saved, get out
	if (firmwareType == FirmwareVersion::Type::Unknown) {
		settings_log::info("FLASH-SETTINGS saved={saved} type={type} major={major} minor={minor} patch={patch}"_f,
		                   false, uint8_t{0}, uint8_t{0}, uint8_t{0}, uint8_t{0});
		resetSettings();
		return;
	}
	settings_log::info("FLASH-SETTINGS saved={saved} type={type} major={major} minor={minor} patch={patch}"_f, true,
	                   static_cast<uint8_t>(firmwareType), buffer[VERSION_MAJOR], buffer[VERSION_MINOR],
	                   buffer[VERSION_PATCH]);

	FirmwareVersion savedVersion = (firmwareType != FirmwareVersion::Type::Community)
	                                   ? FirmwareVersion(firmwareType, {0, 0, 0})
	                                   : FirmwareVersion::community({
	                                         .major = buffer[VERSION_MAJOR],
	                                         .minor = buffer[VERSION_MINOR],
	                                         .patch = buffer[VERSION_PATCH],
	                                     });

	for (int chan = 0; chan < NUM_PHYSICAL_CV_CHANNELS; ++chan) {
		cvEngine.setCVVoltsPerOctave(chan, buffer[CV_VOLTS_PER_OCTAVE + chan]);
		cvEngine.setCVTranspose(chan, buffer[CV_TRANSPOSE + chan], buffer[CV_CENTS + chan]);
	}

	for (int32_t i = 0; i < NUM_GATE_CHANNELS; i++) {
		if (buffer[GATE_TYPE + i] >= kNumGateTypes) {
			cvEngine.setGateType(i, GateType::V_TRIG);
		}
		else {
			cvEngine.setGateType(i, GateType{buffer[GATE_TYPE + i]});
		}
	}

	cvEngine.minGateOffTime = buffer[30];

	playbackHandler.analogClockInputAutoStart = buffer[31];
	playbackHandler.analogInTicksPPQN = buffer[32];
	playbackHandler.analogOutTicksPPQN = buffer[33];
	playbackHandler.midiOutClockEnabled = buffer[34];
	playbackHandler.midiInClockEnabled = buffer[52];
	playbackHandler.tempoMagnitudeMatchingEnabled = buffer[35];

	flashCursor = buffer[36];

	midiEngine.midiThru = buffer[37];

	midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::PLAYBACK_RESTART)].channelOrZone =
	    buffer[38] - 1;
	midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::PLAYBACK_RESTART)].noteOrCC = buffer[39] - 1;
	midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::PLAY)].channelOrZone = buffer[40] - 1;
	midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::PLAY)].noteOrCC = buffer[41] - 1;
	midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::RECORD)].channelOrZone = buffer[42] - 1;
	midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::RECORD)].noteOrCC = buffer[43] - 1;
	midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::TAP)].channelOrZone = buffer[44] - 1;
	midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::TAP)].noteOrCC = buffer[45] - 1;
	midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::LOOP)].channelOrZone = buffer[63] - 1;
	midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::LOOP)].noteOrCC = buffer[64] - 1;
	midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::UNDO)].channelOrZone = buffer[65] - 1;
	midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::UNDO)].noteOrCC = buffer[66] - 1;
	midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::REDO)].channelOrZone = buffer[67] - 1;
	midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::REDO)].noteOrCC = buffer[68] - 1;
	midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::LOOP_CONTINUOUS_LAYERING)].channelOrZone =
	    buffer[70] - 1;
	midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::LOOP_CONTINUOUS_LAYERING)].noteOrCC =
	    buffer[71] - 1;
	midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::FILL)].channelOrZone = buffer[114] - 1;
	midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::FILL)].noteOrCC = buffer[115] - 1;
	midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::NEXT_SONG)].channelOrZone = buffer[179] - 1;
	midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::NEXT_SONG)].noteOrCC = buffer[180] - 1;
	midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::SHIFT)].channelOrZone = buffer[190] - 1;
	midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::SHIFT)].noteOrCC = buffer[191] - 1;

	MIDIDeviceManager::readDeviceReferenceFromFlash(GlobalMIDICommand::PLAYBACK_RESTART, &buffer[80]);
	/* buffer[81]  \
	   buffer[82]   device reference above occupies 4 bytes
	   buffer[83] */
	MIDIDeviceManager::readDeviceReferenceFromFlash(GlobalMIDICommand::PLAY, &buffer[84]);
	/* buffer[85]  \
	   buffer[86]   device reference above occupies 4 bytes
	   buffer[87] */
	MIDIDeviceManager::readDeviceReferenceFromFlash(GlobalMIDICommand::RECORD, &buffer[88]);
	/* buffer[89]  \
	   buffer[90]   device reference above occupies 4 bytes
	   buffer[91] */
	MIDIDeviceManager::readDeviceReferenceFromFlash(GlobalMIDICommand::TAP, &buffer[92]);
	/* buffer[93]  \
	   buffer[94]   device reference above occupies 4 bytes
	   buffer[95] */
	MIDIDeviceManager::readDeviceReferenceFromFlash(GlobalMIDICommand::LOOP, &buffer[96]);
	/* buffer[97]  \
	   buffer[98]   device reference above occupies 4 bytes
	   buffer[99] */
	MIDIDeviceManager::readDeviceReferenceFromFlash(GlobalMIDICommand::LOOP_CONTINUOUS_LAYERING, &buffer[100]);
	/* buffer[101]  \
	   buffer[102]   device reference above occupies 4 bytes
	   buffer[103] */
	MIDIDeviceManager::readDeviceReferenceFromFlash(GlobalMIDICommand::UNDO, &buffer[104]);
	/* buffer[105]  \
	   buffer[106]   device reference above occupies 4 bytes
	   buffer[107] */
	MIDIDeviceManager::readDeviceReferenceFromFlash(GlobalMIDICommand::REDO, &buffer[108]);
	/* buffer[109]  \
	   buffer[110]   device reference above occupies 4 bytes
	   buffer[111] */
	MIDIDeviceManager::readDeviceReferenceFromFlash(GlobalMIDICommand::FILL, &buffer[116]);
	/* buffer[117]  \
	   buffer[118]   device reference above occupies 4 bytes
	   buffer[119] */
	MIDIDeviceManager::readDeviceReferenceFromFlash(GlobalMIDICommand::NEXT_SONG, &buffer[181]);
	/* buffer[182]  \
	   buffer[183]   device reference above occupies 4 bytes
	   buffer[184] */
	MIDIDeviceManager::readDeviceReferenceFromFlash(GlobalMIDICommand::SHIFT, &buffer[192]);
	/* buffer[193]  \
	   buffer[194]   device reference above occupies 4 bytes
	   buffer[195] */

	if (buffer[50] >= kNumInputMonitoringModes) {
		AudioEngine::inputMonitoringMode = InputMonitoringMode::SMART;
	}
	else {
		AudioEngine::inputMonitoringMode = static_cast<InputMonitoringMode>(buffer[50]);
	}

	recordQuantizeLevel = buffer[51] + 8;
	if (recordQuantizeLevel == 10) {
		recordQuantizeLevel = 8; // Since I've deprecated the ZOOM option
	}

	if (buffer[53] == 0u) { // Remove the true!
		defaultRanges[DEFAULT_RANGE_TEMPO].lower = 120;
		defaultRanges[DEFAULT_RANGE_TEMPO].upper = 120;

		defaultRanges[DEFAULT_RANGE_SWING_AMOUNT].lower = 50;
		defaultRanges[DEFAULT_RANGE_SWING_AMOUNT].upper = 50;

		defaultRanges[DEFAULT_RANGE_KEY].lower = 0;
		defaultRanges[DEFAULT_RANGE_KEY].upper = 0;

		defaultScale = 0;
	}

	else {
		defaultRanges[DEFAULT_RANGE_TEMPO].lower = buffer[53];
		defaultRanges[DEFAULT_RANGE_TEMPO].upper = buffer[54];

		defaultRanges[DEFAULT_RANGE_SWING_AMOUNT].lower = buffer[55];
		defaultRanges[DEFAULT_RANGE_SWING_AMOUNT].upper = buffer[56];

		defaultRanges[DEFAULT_RANGE_KEY].lower = buffer[57];
		defaultRanges[DEFAULT_RANGE_KEY].upper = buffer[58];

		if (buffer[59] == deluge::music::kOfficialFirmwareRandomScaleCode) {
			// If the old value was set to RANDOM,
			// import it adapting to the new RANDOM code
			defaultScale = deluge::music::kFlashCodeRandomScale;
		}
		else if (buffer[59] == deluge::music::kOfficialFirmwareNoScaleCode) {
			// If the old value is "NONE"
			// we have already imported the old value,
			// so we can directly load the new one
			defaultScale = buffer[148] == kImportedRandomScaleCode ? deluge::music::kFlashCodeRandomScale : buffer[148];
		}
		else {
			// If the old value is between 0 and 6 (Major to Locrian),
			// import the old scale
			defaultScale = buffer[59];
		}
	}

	shortcutsVersion = buffer[60];
	audioClipRecordMargins = buffer[61];
	playbackHandler.countInBars = buffer[62];
	keyboardLayout =
	    (buffer[69] >= kNumKeyboardLayouts) ? KeyboardLayout::QWERTY : static_cast<KeyboardLayout>(buffer[69]);

	sampleBrowserPreviewMode = buffer[72];

	defaultVelocity = buffer[73];
	if (defaultVelocity >= 128 || defaultVelocity <= 0) {
		defaultVelocity = 64;
	}

	// Range-guarded the same way bytes 165/166 (FILL and ONCE) are, falling back to each slot's
	// `resetSettings` default: `padColourValueRGB` has no arm for a value past `kNumPadColours`, and
	// `src/ui/scenes`' COLOURS page indexes a nine-entry name table with the stored byte
	// (`menu/nodes/settings.cpp`).
	const auto pad_colour = [](uint8_t stored, deluge::gui::PadColour fallback) {
		return stored >= deluge::gui::kNumPadColours ? fallback : static_cast<deluge::gui::PadColour>(stored);
	};
	padColours[PAD_COLOUR_ACTIVE] = pad_colour(buffer[74], deluge::gui::GREEN);
	padColours[PAD_COLOUR_STOPPED] = pad_colour(buffer[75], deluge::gui::RED);
	padColours[PAD_COLOUR_MUTED] = pad_colour(buffer[76], deluge::gui::YELLOW);
	padColours[PAD_COLOUR_SOLOED] = pad_colour(buffer[77], deluge::gui::BLUE);

	defaultMagnitude = buffer[78];

	MIDIDeviceManager::differentiatingInputsByDevice = buffer[79];

	defaultBendRange[BEND_RANGE_MAIN] = buffer[112];
	if (!defaultBendRange[BEND_RANGE_MAIN]) {
		defaultBendRange[BEND_RANGE_MAIN] = 12;
	}

	if (buffer[113] >= kNumMIDITakeoverModes) {
		midiEngine.midiTakeover = MIDITakeoverMode::JUMP;
	}
	else {
		midiEngine.midiTakeover = static_cast<MIDITakeoverMode>(buffer[113]);
	}

	// 114 and 115, and 116-119 used further up

	gridAllowGreenSelection = buffer[120];
	if (buffer[121] >= util::to_underlying(GridDefaultActiveModeMaxElement)) {
		defaultGridActiveMode = GridDefaultActiveMode::GridDefaultActiveModeSelection;
	}
	else {
		defaultGridActiveMode = static_cast<GridDefaultActiveMode>(buffer[121]);
	}

	defaultMetronomeVolume = buffer[122];
	if (defaultMetronomeVolume > kMaxMenuMetronomeVolumeValue
	    || defaultMetronomeVolume < kMinMenuMetronomeVolumeValue) {
		defaultMetronomeVolume = kMaxMenuMetronomeVolumeValue;
	}
	AudioEngine::metronome.setVolume(defaultMetronomeVolume);

	if (buffer[123] >= util::to_underlying(SessionLayoutTypeMaxElement)) {
		defaultSessionLayout = SessionLayoutType::SessionLayoutTypeRows;
	}
	else {
		defaultSessionLayout = static_cast<SessionLayoutType>(buffer[123]);
	}

	if (buffer[124] >= util::to_underlying(KeyboardLayoutTypeMaxElement)) {
		defaultKeyboardLayout = KeyboardLayoutType::KeyboardLayoutTypeIsomorphic;
	}
	else {
		defaultKeyboardLayout = static_cast<KeyboardLayoutType>(buffer[124]);
	}

	gridEmptyPadsUnarm = buffer[125];

	// Between c1.1 and c1.2, MIDI-follow settings lived in flash bytes 126-145. c1.3 moved them into
	// SETTINGS/MIDIFollow.XML, which left everyone upgrading from 1.2 with MIDI follow silently switched off - the new
	// file has no record of the old settings, so every follow channel came back as MIDI_CHANNEL_NONE and nothing
	// reached the instruments. Pull them out of flash one last time; the MIDI settings' first load runs shortly after
	// us, imports them into SETTINGS/MIDI/Follow.json, and only once that is saved stamps this firmware's version into
	// flash so we stop.
	//
	// This only works while the old bytes survive. writeSettings() zero-fills the whole buffer and no longer writes
	// 126-145, so the first settings write on c1.3 destroys them - which is also why this can't be driven off the
	// values themselves (a zeroed byte 126 is indistinguishable from a genuine "channel 1").
	if (savedVersion.type() == FirmwareVersion::Type::Community
	    && savedVersion >= kFirstVersionWithLegacyMidiFollowBlock && savedVersion < kFirstVersionWithMidiFollowXML
	    && areLegacyMidiFollowSettingsValid(buffer)) {
		midiEngine.midiFollowChannelType[util::to_underlying(MIDIFollowChannelType::A)].channelOrZone = buffer[126];
		midiEngine.midiFollowChannelType[util::to_underlying(MIDIFollowChannelType::B)].channelOrZone = buffer[127];
		midiEngine.midiFollowChannelType[util::to_underlying(MIDIFollowChannelType::C)].channelOrZone = buffer[128];
		MIDIDeviceManager::readMidiFollowDeviceReferenceFromFlash(MIDIFollowChannelType::A, &buffer[134]);
		/* buffer[135]  \
		   buffer[136]   device reference above occupies 4 bytes
		   buffer[137] */
		MIDIDeviceManager::readMidiFollowDeviceReferenceFromFlash(MIDIFollowChannelType::B, &buffer[138]);
		/* buffer[139]  \
		   buffer[140]   device reference above occupies 4 bytes
		   buffer[141] */
		MIDIDeviceManager::readMidiFollowDeviceReferenceFromFlash(MIDIFollowChannelType::C, &buffer[142]);
		/* buffer[143]  \
		   buffer[144]   device reference above occupies 4 bytes
		   buffer[145] */
		midiEngine.midiFollowKitRootNote = buffer[129];
		midiEngine.midiFollowDisplayParam = !!buffer[130];
		// The feedback channel was stored as a MIDIFollowChannelType numbered {A, B, C, NONE}. It is now a
		// MIDIFollowFeedbackChannelType numbered {NONE, A, B, C, ...}, so the stored 3 becomes NONE and A/B/C shift
		// up by one.
		midiEngine.midiFollowFeedbackChannelType = (buffer[131] == kLegacyMidiFollowChannelTypeNone)
		                                               ? MIDIFollowFeedbackChannelType::NONE
		                                               : static_cast<MIDIFollowFeedbackChannelType>(buffer[131] + 1);
		midiEngine.midiFollowFeedbackAutomation = static_cast<MIDIFollowFeedbackAutomationMode>(buffer[132]);
		midiEngine.midiFollowFeedbackFilter = !!buffer[133];

		legacyMidiFollowSettingsPending = true;
	}

	gridEmptyPadsCreateRec = buffer[146];

	midiEngine.midiSelectKitRow = buffer[147];

	if (savedVersion.type() != FirmwareVersion::Type::Community) {
		resetAutomationSettings();
	}
	else {
		if (areAutomationSettingsValid(buffer)) {
			automationInterpolate = buffer[149];
			automationClear = buffer[150];
			automationShift = buffer[151];
			automationNudgeNote = buffer[152];
			automationDisableAuditionPadShortcuts = buffer[153];
		}
		else {
			resetAutomationSettings();
		}
	}

	keyboardFunctionsVelocityGlide = buffer[154];
	keyboardFunctionsModwheelGlide = buffer[155];

	midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::TRANSPOSE)].channelOrZone = buffer[156] - 1;
	midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::TRANSPOSE)].noteOrCC = buffer[157] - 1;
	MIDIDeviceManager::readDeviceReferenceFromFlash(GlobalMIDICommand::TRANSPOSE, &buffer[158]);
	/* buffer[159]  \
	   buffer[160]   device reference above occupies 4 bytes
	   buffer[161] */

	if (buffer[162] >= kNumMIDITransposeControlMethods) {
		MIDITranspose::controlMethod = MIDITransposeControlMethod::INKEY;
	}
	else {
		MIDITranspose::controlMethod = static_cast<MIDITransposeControlMethod>(buffer[162]);
	}

	if (buffer[163] >= kNumStartupSongMode) {
		defaultStartupSongMode = StartupSongMode::BLANK;
	}
	else {
		defaultStartupSongMode = static_cast<StartupSongMode>(buffer[163]);
	}

	defaultPadBrightness = buffer[164] == 0 ? kMaxLedBrightness : buffer[164];

	if (buffer[165] >= deluge::gui::kNumPadColours) {
		padColours[PAD_COLOUR_FILL] = deluge::gui::AMBER;
	}
	else {
		padColours[PAD_COLOUR_FILL] = static_cast<deluge::gui::PadColour>(buffer[165]);
	}
	// Byte 166 is the ONCE colour (`writeSettings` below writes it from `padColours[PAD_COLOUR_ONCE]`).
	if (buffer[166] >= deluge::gui::kNumPadColours) {
		padColours[PAD_COLOUR_ONCE] = deluge::gui::MAGENTA;
	}
	else {
		padColours[PAD_COLOUR_ONCE] = static_cast<deluge::gui::PadColour>(buffer[166]);
	}
	if (padColours[PAD_COLOUR_FILL] == deluge::gui::RED && padColours[PAD_COLOUR_ONCE] == deluge::gui::RED) {
		// Reset to default if both red, as they will be first time.
		padColours[PAD_COLOUR_FILL] = deluge::gui::AMBER;
		padColours[PAD_COLOUR_ONCE] = deluge::gui::MAGENTA;
	}

	keptSliceMode = {};
	if (buffer[167] == kMainSliceModeFifth) {
		defaultSliceMode = SampleRepeatMode::Stretch;
		keptSliceMode.keep(kMainSliceModeFifth, util::to_underlying(SampleRepeatMode::Stretch));
	}
	else if (buffer[167] >= kNumRepeatModes) {
		defaultSliceMode = SampleRepeatMode::Cut;
	}
	else {
		defaultSliceMode = static_cast<SampleRepeatMode>(buffer[167]);
	}

	if (buffer[169] != 0 && buffer[169] != 1) {
		highCPUUsageIndicator = false;
	}
	else {
		highCPUUsageIndicator = buffer[169];
	}

	defaultHoldTime = buffer[170];
	if (defaultHoldTime > 20 || defaultHoldTime <= 0) {
		defaultHoldTime = 2;
	}
	holdTime = (defaultHoldTime * kSampleRate) / 20;

	defaultSwingInterval = buffer[171];
	if (defaultSwingInterval < MIN_SWING_INERVAL || MAX_SWING_INTERVAL < defaultSwingInterval) {
		defaultSwingInterval = 8 - defaultMagnitude; // 16th notes
	}

	if (savedVersion < FirmwareVersion::community({1, 2, 0})) {
		defaultDisabledScales = {};
	}
	else {
		defaultDisabledScales = deluge::music::built_in_scales().set_from_bits((buffer[173] << 8) | buffer[172]);
	}

	if (buffer[174] != 0 && buffer[174] != 1) {
		accessibilityShortcuts = false;
	}
	else {
		accessibilityShortcuts = buffer[174];
	}

	if (buffer[175] < 0 && buffer[175] > util::to_underlying(MenuHighlighting::NO_INVERSION)) {
		accessibilityMenuHighlighting = MenuHighlighting::PARTIAL_INVERSION;
	}
	else {
		accessibilityMenuHighlighting = static_cast<MenuHighlighting>(buffer[175]);
	}
	deluge::hid::display::oled_canvas::Canvas::menuHighlightingInverts =
	    (FlashStorage::accessibilityMenuHighlighting != MenuHighlighting::NO_INVERSION);

	if (buffer[176] < 0 && buffer[176] > util::to_underlying(OutputType::AUDIO)) {
		defaultNewClipType = OutputType::SYNTH;
	}
	else {
		defaultNewClipType = static_cast<OutputType>(buffer[176]);
	}

	if (buffer[177] != 0 && buffer[177] != 1) {
		defaultUseLastClipType = true;
	}
	else {
		defaultUseLastClipType = buffer[177];
	}

	if (buffer[178] >= kNumThresholdRecordingModes) {
		defaultThresholdRecordingMode = ThresholdRecordingMode::OFF;
	}
	else {
		defaultThresholdRecordingMode = static_cast<ThresholdRecordingMode>(buffer[178]);
	}

	if (buffer[185] >= util::to_underlying(FavouritesDefaultLayoutMaxElement)) {
		defaultFavouritesLayout = FavouritesDefaultLayout::FavouritesDefaultLayoutFavorites;
	}
	else {
		defaultFavouritesLayout = static_cast<FavouritesDefaultLayout>(buffer[185]);
	}

	if (buffer[189] != util::to_underlying(Polarity::Bipolar)
	    && buffer[189] != util::to_underlying(Polarity::Unipolar)) {
		defaultPatchCablePolarity = Polarity::Bipolar;
	}
	else {
		defaultPatchCablePolarity = static_cast<Polarity>(buffer[189]);
	}

	// Bytes 196-197 hold the screensaver settings, and take the shipped defaults on any unit that
	// has never saved them -- which is how an upgrading unit picks the screensaver up.
	//
	// Byte 196 can't detect that case by itself: such a unit has both bytes zeroed, because
	// writeSettings() clears the whole buffer first, and a zeroed mode byte is indistinguishable
	// from a deliberate OFF. Two signals cover it between them. The version says whether the last
	// firmware to save predates the setting, which catches anything released, official firmware
	// included. It can't catch a 1.3.0 nightly from before the setting landed, though, since every
	// build off this tree stamps the same 1.3.0 -- so the timeout covers that: zero is outside the
	// range this firmware ever writes, so it too only occurs on a unit that has never saved here.
	if (savedVersion < FirmwareVersion::community({1, 3, 0}) || buffer[197] < kMinScreensaverTimeoutMinutes
	    || buffer[197] > kMaxScreensaverTimeoutMinutes) {
		screensaverMode = kDefaultScreensaverMode;
		screensaverTimeoutMinutes = kDefaultScreensaverTimeoutMinutes;
	}
	else {
		screensaverTimeoutMinutes = buffer[197];
		// The block has been written, so an OFF here is the user's choice and is honoured. Only a
		// corrupt out-of-range mode falls back.
		screensaverMode =
		    (buffer[196] < kNumScreensaverModes) ? static_cast<ScreensaverMode>(buffer[196]) : kDefaultScreensaverMode;
	}

	usbAudioEnabled = (buffer[198] != kUsbAudioOff);
	keptUsbAudioMode = {};
	if (buffer[198] == kMainUsbAudioMultitrack) {
		keptUsbAudioMode.keep(kMainUsbAudioMultitrack, 0); // plays as stereo, written as 0
	}
	usb_audio::directMonitoring = (buffer[199] != 1);
	usb_audio::outputSource = (buffer[200] < usb_audio::kNumOutputSources)
	                              ? static_cast<usb_audio::OutputSource>(buffer[200])
	                              : usb_audio::OutputSource::MAIN_MIX;
	usbRole = (buffer[255] <= DELUGE_USB_ROLE_DEVICES) ? static_cast<DelugeUsbRole>(buffer[255]) : DELUGE_USB_ROLE_AUTO;

	// main's caps, with main's range check: a value out of range (an unsaved 0 among them) is the default
	auto read_multiplier = [&](size_t index, uint16_t maximum, uint16_t fallback) -> uint16_t {
		const uint16_t value = buffer[index] | (buffer[index + 1] << 8);
		return (value >= kMinEncoderMultiplier && value <= maximum) ? value : fallback;
	};
	gold_encoder_multiplier = read_multiplier(201, kMaxGoldEncoderMultiplier, kDefaultGoldEncoderMultiplier);
	black_encoder_multiplier = read_multiplier(203, kMaxBlackEncoderMultiplier, kDefaultBlackEncoderMultiplier);
}

/// Sanity-check the pre-c1.3 MIDI-follow block (bytes 126-145) before migrating it. Same checks the deleted
/// areMidiFollowSettingsValid() used, against the enum values as they were numbered back then.
static bool areLegacyMidiFollowSettingsValid(std::span<uint8_t> buffer) {
	// follow channel A/B/C
	for (int32_t i = 126; i <= 128; i++) {
		if (buffer[i] >= NUM_CHANNELS && buffer[i] != MIDI_CHANNEL_NONE) {
			return false;
		}
	}
	// midiFollowKitRootNote
	if (buffer[129] > kMaxMIDIValue) {
		return false;
	}
	// midiFollowDisplayParam
	if (buffer[130] != 0 && buffer[130] != 1) {
		return false;
	}
	// midiFollowFeedbackChannelType
	if (buffer[131] > kLegacyMidiFollowChannelTypeNone) {
		return false;
	}
	// midiFollowFeedbackAutomation
	if (buffer[132] > util::to_underlying(kLastValidMIDIFollowFeedbackAutomationMode)) {
		return false;
	}
	// midiFollowFeedbackFilter
	if (buffer[133] != 0 && buffer[133] != 1) {
		return false;
	}

	return true;
}

static bool areAutomationSettingsValid(std::span<uint8_t> buffer) {
	// automationInterpolate
	if (buffer[149] != 0 && buffer[149] != 1) {
		return false;
	}
	// automationClear
	else if (buffer[150] != 0 && buffer[150] != 1) {
		return false;
	}
	// automationShift
	else if (buffer[151] != 0 && buffer[151] != 1) {
		return false;
	}
	// automationNudgeNote
	else if (buffer[152] != 0 && buffer[152] != 1) {
		return false;
	}
	// automationDisableAuditionPadShortcuts
	else if (buffer[153] != 0 && buffer[153] != 1) {
		return false;
	}

	return true;
}

void writeSettings() {
	std::span<uint8_t> buffer{(uint8_t*)miscStringBuffer, kFilenameBufferSize};
	std::fill(buffer.begin(), buffer.end(), 0);

	buffer[FIRMWARE_TYPE] = util::to_underlying(current_firmware_version().type());
	buffer[VERSION_MAJOR] = current_firmware_version().version().major;
	buffer[VERSION_MINOR] = current_firmware_version().version().minor;
	buffer[VERSION_PATCH] = current_firmware_version().version().patch;

	buffer[12] = cvEngine.cvChannels[0].voltsPerOctave;
	buffer[13] = cvEngine.cvChannels[1].voltsPerOctave;

	buffer[14] = cvEngine.cvChannels[0].transpose;
	buffer[15] = cvEngine.cvChannels[1].transpose;

	buffer[18] = cvEngine.cvChannels[0].cents;
	buffer[19] = cvEngine.cvChannels[1].cents;

	for (int32_t i = 0; i < NUM_GATE_CHANNELS; i++) {
		buffer[22 + i] = util::to_underlying(cvEngine.gateChannels[i].mode);
	}

	buffer[30] = cvEngine.minGateOffTime;
	buffer[31] = playbackHandler.analogClockInputAutoStart;
	buffer[32] = playbackHandler.analogInTicksPPQN;
	buffer[33] = playbackHandler.analogOutTicksPPQN;
	buffer[34] = playbackHandler.midiOutClockEnabled;
	buffer[52] = playbackHandler.midiInClockEnabled;
	buffer[35] = playbackHandler.tempoMagnitudeMatchingEnabled;
	buffer[36] = flashCursor;
	buffer[37] = midiEngine.midiThru;
	buffer[38] =
	    midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::PLAYBACK_RESTART)].channelOrZone + 1;
	buffer[39] = midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::PLAYBACK_RESTART)].noteOrCC + 1;
	buffer[40] = midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::PLAY)].channelOrZone + 1;
	buffer[41] = midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::PLAY)].noteOrCC + 1;
	buffer[42] = midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::RECORD)].channelOrZone + 1;
	buffer[43] = midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::RECORD)].noteOrCC + 1;
	buffer[44] = midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::TAP)].channelOrZone + 1;
	buffer[45] = midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::TAP)].noteOrCC + 1;
	buffer[63] = midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::LOOP)].channelOrZone + 1;
	buffer[64] = midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::LOOP)].noteOrCC + 1;
	buffer[65] = midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::UNDO)].channelOrZone + 1;
	buffer[66] = midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::UNDO)].noteOrCC + 1;
	buffer[67] = midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::REDO)].channelOrZone + 1;
	buffer[68] = midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::REDO)].noteOrCC + 1;
	buffer[70] =
	    midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::LOOP_CONTINUOUS_LAYERING)].channelOrZone
	    + 1;
	buffer[71] =
	    midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::LOOP_CONTINUOUS_LAYERING)].noteOrCC + 1;
	buffer[114] = midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::FILL)].channelOrZone + 1;
	buffer[115] = midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::FILL)].noteOrCC + 1;
	buffer[179] = midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::NEXT_SONG)].channelOrZone + 1;
	buffer[180] = midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::NEXT_SONG)].noteOrCC + 1;
	buffer[190] = midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::SHIFT)].channelOrZone + 1;
	buffer[191] = midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::SHIFT)].noteOrCC + 1;

	/* Global MIDI command device references - these occupy 4 bytes each */
	MIDIDeviceManager::writeDeviceReferenceToFlash(GlobalMIDICommand::PLAYBACK_RESTART, &buffer[80]);
	/* buffer[81]  \
	   buffer[82]   device reference above occupies 4 bytes
	   buffer[83] */
	MIDIDeviceManager::writeDeviceReferenceToFlash(GlobalMIDICommand::PLAY, &buffer[84]);
	/* buffer[85]  \
	   buffer[86]   device reference above occupies 4 bytes
	   buffer[87] */
	MIDIDeviceManager::writeDeviceReferenceToFlash(GlobalMIDICommand::RECORD, &buffer[88]);
	/* buffer[89]  \
	   buffer[90]   device reference above occupies 4 bytes
	   buffer[91] */
	MIDIDeviceManager::writeDeviceReferenceToFlash(GlobalMIDICommand::TAP, &buffer[92]);
	/* buffer[93]  \
	   buffer[94]   device reference above occupies 4 bytes
	   buffer[95] */
	MIDIDeviceManager::writeDeviceReferenceToFlash(GlobalMIDICommand::LOOP, &buffer[96]);
	/* buffer[97]  \
	   buffer[98]   device reference above occupies 4 bytes
	   buffer[99] */
	MIDIDeviceManager::writeDeviceReferenceToFlash(GlobalMIDICommand::LOOP_CONTINUOUS_LAYERING, &buffer[100]);
	/* buffer[101]  \
	   buffer[102]   device reference above occupies 4 bytes
	   buffer[103] */
	MIDIDeviceManager::writeDeviceReferenceToFlash(GlobalMIDICommand::UNDO, &buffer[104]);
	/* buffer[105]  \
	   buffer[106]   device reference above occupies 4 bytes
	   buffer[107] */
	MIDIDeviceManager::writeDeviceReferenceToFlash(GlobalMIDICommand::REDO, &buffer[108]);
	/* buffer[109]  \
	   buffer[110]   device reference above occupies 4 bytes
	   buffer[111] */
	MIDIDeviceManager::writeDeviceReferenceToFlash(GlobalMIDICommand::FILL, &buffer[116]);
	/* buffer[117]  \
	   buffer[118]   device reference above occupies 4 bytes
	   buffer[119] */
	MIDIDeviceManager::writeDeviceReferenceToFlash(GlobalMIDICommand::NEXT_SONG, &buffer[181]);
	/* buffer[182]  \
	   buffer[183]   device reference above occupies 4 bytes
	   buffer[184] */
	MIDIDeviceManager::writeDeviceReferenceToFlash(GlobalMIDICommand::SHIFT, &buffer[192]);
	/* buffer[193]  \
	   buffer[194]   device reference above occupies 4 bytes
	   buffer[195] */

	buffer[50] = util::to_underlying(AudioEngine::inputMonitoringMode);

	buffer[51] = recordQuantizeLevel - 8;

	buffer[53] = defaultRanges[DEFAULT_RANGE_TEMPO].lower;
	buffer[54] = defaultRanges[DEFAULT_RANGE_TEMPO].upper;

	buffer[55] = defaultRanges[DEFAULT_RANGE_SWING_AMOUNT].lower;
	buffer[56] = defaultRanges[DEFAULT_RANGE_SWING_AMOUNT].upper;

	buffer[57] = defaultRanges[DEFAULT_RANGE_KEY].lower;
	buffer[58] = defaultRanges[DEFAULT_RANGE_KEY].upper;

	buffer[59] =
	    deluge::music::kOfficialFirmwareNoScaleCode; // tombstone value for official firmware Default Scale slot
	buffer[148] = defaultScale;
	buffer[60] = shortcutsVersion;

	buffer[61] = audioClipRecordMargins;
	buffer[62] = playbackHandler.countInBars;

	buffer[69] = util::to_underlying(keyboardLayout);
	buffer[72] = sampleBrowserPreviewMode;

	buffer[73] = defaultVelocity;

	buffer[74] = padColours[PAD_COLOUR_ACTIVE];
	buffer[75] = padColours[PAD_COLOUR_STOPPED];
	buffer[76] = padColours[PAD_COLOUR_MUTED];
	buffer[77] = padColours[PAD_COLOUR_SOLOED];

	buffer[78] = defaultMagnitude;
	buffer[79] = MIDIDeviceManager::differentiatingInputsByDevice;

	buffer[112] = defaultBendRange[BEND_RANGE_MAIN];

	buffer[113] = util::to_underlying(midiEngine.midiTakeover);
	// 114, 115, and 116-119 used further up

	buffer[120] = gridAllowGreenSelection;
	buffer[121] = util::to_underlying(defaultGridActiveMode);

	buffer[122] = defaultMetronomeVolume;

	buffer[123] = util::to_underlying(defaultSessionLayout);
	buffer[124] = util::to_underlying(defaultKeyboardLayout);

	buffer[125] = gridEmptyPadsUnarm;

	buffer[146] = gridEmptyPadsCreateRec;

	buffer[147] = midiEngine.midiSelectKitRow;

	buffer[149] = automationInterpolate;
	buffer[150] = automationClear;
	buffer[151] = automationShift;
	buffer[152] = automationNudgeNote;
	buffer[153] = automationDisableAuditionPadShortcuts;

	buffer[154] = keyboardFunctionsVelocityGlide;
	buffer[155] = keyboardFunctionsModwheelGlide;

	buffer[156] = midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::TRANSPOSE)].channelOrZone + 1;
	buffer[157] = midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::TRANSPOSE)].noteOrCC + 1;
	MIDIDeviceManager::writeDeviceReferenceToFlash(GlobalMIDICommand::TRANSPOSE, &buffer[158]);
	/* buffer[159]  \
	   buffer[160]   device reference above occupies 4 bytes
	   buffer[161] */
	buffer[162] = util::to_underlying(MIDITranspose::controlMethod);

	buffer[163] = util::to_underlying(defaultStartupSongMode);
	buffer[164] = defaultPadBrightness;

	buffer[165] = padColours[PAD_COLOUR_FILL];
	buffer[166] = padColours[PAD_COLOUR_ONCE];

	buffer[167] = keptSliceMode.write(util::to_underlying(defaultSliceMode));

	buffer[169] = highCPUUsageIndicator;

	buffer[170] = defaultHoldTime;

	buffer[171] = defaultSwingInterval;

	const uint64_t disabledBits = deluge::music::built_in_scales().bits_of(defaultDisabledScales);
	buffer[172] = 0xff & disabledBits;
	buffer[173] = 0xff & (disabledBits >> 8);

	buffer[174] = accessibilityShortcuts;
	buffer[175] = util::to_underlying(accessibilityMenuHighlighting);

	buffer[176] = util::to_underlying(defaultNewClipType);
	buffer[177] = defaultUseLastClipType;

	buffer[178] = util::to_underlying(defaultThresholdRecordingMode);

	buffer[185] = util::to_underlying(defaultFavouritesLayout);

	buffer[188] = 1; // formerly defaultUseSharps: keeps older firmware on sharps

	buffer[189] = util::to_underlying(defaultPatchCablePolarity);

	buffer[196] = util::to_underlying(screensaverMode);
	buffer[197] = screensaverTimeoutMinutes;

	buffer[198] = keptUsbAudioMode.write(usbAudioEnabled ? 0 : kUsbAudioOff);
	buffer[199] = usb_audio::directMonitoring ? 0 : 1;
	buffer[200] = util::to_underlying(usb_audio::outputSource);
	buffer[201] = gold_encoder_multiplier & 0xff;
	buffer[202] = gold_encoder_multiplier >> 8;
	buffer[203] = black_encoder_multiplier & 0xff;
	buffer[204] = black_encoder_multiplier >> 8;
	buffer[255] = usbRole;

	deluge_flash_erase(0);
	deluge_flash_program(0, buffer.data(), 256);
}

} // namespace FlashStorage
