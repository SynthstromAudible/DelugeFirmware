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

#include "deluge.h"

#include "RZA1/sdhi/inc/sdif.h"
#include "definitions_cxx.hpp"
#include "drivers/pic/pic.h"
#include "gui/ui/audio_recorder.h"
#include "gui/ui/browser/browser.h"
#include "gui/ui/keyboard/keyboard_screen.h"
#include "gui/ui/load/load_instrument_preset_ui.h"
#include "gui/ui/load/load_song_ui.h"
#include "gui/ui/mic_velocity_calibration.h"
#include "gui/ui/save/save_instrument_preset_ui.h"
#include "gui/ui/save/save_song_ui.h"
#include "gui/ui/sound_editor.h"
#include "gui/ui/ui.h"
#include "gui/ui_timer_manager.h"
#include "gui/views/arranger_view.h"
#include "gui/views/audio_clip_view.h"
#include "gui/views/automation_view.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/session_view.h"
#include "gui/views/view.h"
#include "hid/buttons.h"
#include "hid/display/display.h"
#include "hid/display/oled.h"
#include "hid/display/screensaver.h"
#include "hid/display/seven_segment.h"
#include "hid/encoder_input.h"
#include "hid/encoders.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "hid/matrix/matrix_driver.h"
#include "hid/mic_velocity/mic_velocity.h"
#include "io/debug/log.h"
#include "io/midi/midi_device_manager.h"
#include "io/midi/midi_engine.h"
#include "io/midi/midi_follow.h"
#include "lib/printf.h" // IWYU pragma: keep this over rides printf with a non allocating version
#include "memory/general_memory_allocator.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/instrument_clip_minder.h"
#include "model/output.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "modulation/params/param_manager.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/session.h"
#include "processing/engines/audio_engine.h"
#include "processing/engines/cv_engine.h"
#include "scheduler_api.h"
#include "storage/audio/audio_file_manager.h"
#include "storage/flash_storage.h"
#include "storage/smsysex.h"
#include "storage/storage_manager.h"
#include "util/misc.h"
#include "util/pack.h"
#include <array>
#include <stdlib.h>

#include "RZA1/cache/cache.h"

extern "C" {
#include "RZA1/gpio/gpio.h"
#include "RZA1/oled/oled_low_level.h"
#include "drivers/oled/oled.h"
#include "drivers/ssi/ssi.h"
#include "drivers/uart/uart.h"
#include "fatfs/ff.h"

#include "RZA1/rspi/rspi.h"
#include "RZA1/spibsc/spibsc_Deluge_setup.h"
}

namespace encoders = deluge::hid::encoders;

extern uint8_t currentlyAccessingCard;

extern "C" void disk_timerproc(UINT msPassed);

Song* currentSong = nullptr;
Song* preLoadedSong = nullptr;
bool preLoadedSongIsComplete = false;

bool sdRoutineLock = false;

bool allowSomeUserActionsEvenWhenInCardRoutine = false;

extern "C" void midiAndGateTimerGoneOff(void) {
	// only sends what's due now, and re-arms the timer for anything still to come
	AudioEngine::midiGateOutputTimerFired();
}

uint32_t timeNextGraphicsTick = 0;

int32_t voltageReadingLastTime = 65535 * 3300;
uint8_t batteryCurrentRegion = 2;
uint16_t batteryMV;
bool batteryLEDState = false;

void batteryLEDBlink() {
	setOutputState(BATTERY_LED.port, BATTERY_LED.pin, batteryLEDState);
	int32_t blinkPeriod = ((int32_t)batteryMV - 2630) * 3;
	blinkPeriod = std::min(blinkPeriod, 500_i32);
	blinkPeriod = std::max(blinkPeriod, 60_i32);
	uiTimerManager.setTimer(TimerName::BATT_LED_BLINK, blinkPeriod);
	batteryLEDState = !batteryLEDState;
}

void inputRoutine() {
	disk_timerproc(UI_MS_PER_REFRESH);

	// Check if mono output cable plugged in
	bool outputPluggedInL = readInput(LINE_OUT_DETECT_L.port, LINE_OUT_DETECT_L.pin) != 0u;
	bool outputPluggedInR = readInput(LINE_OUT_DETECT_R.port, LINE_OUT_DETECT_R.pin) != 0u;

	bool headphoneNow = readInput(HEADPHONE_DETECT.port, HEADPHONE_DETECT.pin) != 0u;
	if (headphoneNow != AudioEngine::headphonesPluggedIn) {
		D_PRINT("headphone %d", headphoneNow);
		AudioEngine::headphonesPluggedIn = headphoneNow;
	}

	bool micNow = readInput(MIC_DETECT.port, MIC_DETECT.pin) == 0u;
	if (micNow != AudioEngine::micPluggedIn) {
		D_PRINT("mic %d", micNow);
		AudioEngine::micPluggedIn = micNow;
		renderUIsForOled();
	}

	AudioEngine::lineOutPluggedIn = outputPluggedInL || outputPluggedInR;
	AudioEngine::speakerOn = (!AudioEngine::headphonesPluggedIn && !outputPluggedInR && !outputPluggedInL);
	setOutputState(SPEAKER_ENABLE.port, SPEAKER_ENABLE.pin, AudioEngine::speakerOn);

	AudioEngine::renderInStereo =
	    (AudioEngine::headphonesPluggedIn || outputPluggedInR || AudioEngine::isAnyInternalRecordingHappening());

	bool lineInNow = readInput(LINE_IN_DETECT.port, LINE_IN_DETECT.pin) != 0u;
	if (lineInNow != AudioEngine::lineInPluggedIn) {
		D_PRINTLN("line in %d", lineInNow);
		AudioEngine::lineInPluggedIn = lineInNow;
		renderUIsForOled();
	}

	deluge::mic_velocity::update(); // Plugging into the mic or line-in jack turns the internal mic off

	// Battery voltage
	// If analog read is ready...

	if (ADC.ADCSR & (1 << 15)) {
		int32_t numericReading = ADC.ADDRF;
		// Apply LPF
		int32_t voltageReading = numericReading * 3300;
		int32_t distanceToGo = voltageReading - voltageReadingLastTime;
		voltageReadingLastTime += distanceToGo >> 4;

		// We only >> by 15 so that we intentionally double the value, because the incoming voltage is halved by a
		// resistive divider already
		batteryMV = (voltageReadingLastTime) >> 15;
		// D_PRINT("batt mV: ");
		// D_PRINTLN(batteryMV);

		// See if we've reached threshold to change verdict on battery level

		if (batteryCurrentRegion == 0) {
			if (batteryMV > 2950) {
makeBattLEDSolid:
				batteryCurrentRegion = 1;
				setOutputState(BATTERY_LED.port, BATTERY_LED.pin, false);
				uiTimerManager.unsetTimer(TimerName::BATT_LED_BLINK);
			}
		}
		else if (batteryCurrentRegion == 1) {
			if (batteryMV < 2900) {
				batteryCurrentRegion = 0;
				batteryLEDBlink();
			}

			else if (batteryMV > 3300) {
				batteryCurrentRegion = 2;
				setOutputState(BATTERY_LED.port, BATTERY_LED.pin, true);
				uiTimerManager.unsetTimer(TimerName::BATT_LED_BLINK);
			}
		}
		else {
			if (batteryMV < 3200) {
				goto makeBattLEDSolid;
			}
		}
	}

	// Set up for next analog read
	ADC.ADCSR = (1 << 13) | (0b011 << 6) | SYS_VOLT_SENSE_PIN;

	MIDIDeviceManager::slowRoutine();

	uiTimerManager.setTimer(TimerName::READ_INPUTS, 100);
}

int32_t nextPadPressIsOn = USE_DEFAULT_VELOCITY; // Not actually used for 40-pad
bool alreadyDoneScroll = false;
bool waitingForSDRoutineToEnd = false;

extern uint8_t anythingInitiallyAttachedAsUSBHost;

bool closedPeripheral = false;

extern "C" {
/// Wait for one second
uint32_t timeUSBInitializationEnds = kSampleRate;
uint8_t usbInitializationPeriodComplete = 0;

void setTimeUSBInitializationEnds(int32_t timeFromNow) {
	timeUSBInitializationEnds = AudioEngine::audioSampleTimer + timeFromNow;
	usbInitializationPeriodComplete = 0;
}
}

extern "C" void openUSBHost(void);
extern "C" void closeUSBHost();
extern "C" void openUSBPeripheral();
extern "C" void closeUSBPeripheral(void);

uint32_t picFirmwareVersion = 0;
bool picSaysOLEDPresent = false;

namespace Deluge {
void factoryReset() {
	display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_FACTORY_RESET));
	FlashStorage::factoryReset(false);
	runtimeFeatureSettings.factoryReset(false);
	midiFollow.factoryReset(false);
	MIDIDeviceManager::factoryReset(false);
}
} // namespace Deluge

bool isShortPress(uint32_t pressTime) {
	return ((int32_t)(AudioEngine::audioSampleTimer - pressTime) < FlashStorage::holdTime);
}

void readButtonsAndPadsOnce();
uint8_t buttonsAndPadsTaskPriority = 0;

/// Sends a pad or button edge on to the UI. velocity: 0 for a release; for a press, USE_DEFAULT_VELOCITY or what it
/// was measured at.
ActionResult sendPadOrButton(PIC::Response value, int32_t velocity) {
	if (Pad::isPad(util::to_underlying(value))) {
		auto p = Pad(util::to_underlying(value));
		/* while this function takes an int32_t for velocity, 255 indicates to the downstream audition pad
		 * function that it should use the default velocity for the instrument
		 */
		ActionResult result = matrixDriver.padAction(p.x, p.y, velocity);
		if (velocity) {
			Buttons::ignoreCurrentShiftForSticky();
		}
		return result;
	}
	return Buttons::buttonAction(deluge::hid::Button(value), velocity, sdRoutineLock);
}

// Mic velocity (hid/mic_velocity.h): a press that plays notes at its velocity waits here for its thump, with anything
// that has to stay behind it (that pad's release; the "no presses happening" safety net). Everything else goes on
// as it arrives.
struct QueuedEvent {
	PIC::Response value;
	int32_t velocity; ///< As it'll be sent (see sendPadOrButton)
	uint32_t arrived; ///< On mic velocity's frame clock
	bool measured;    ///< Measured, or doesn't need it
};
constexpr size_t kEventQueueSize = 32;
std::array<QueuedEvent, kEventQueueSize> eventQueue;
size_t eventQueueHead = 0;
size_t eventQueueCount = 0;
bool micVelocityRetryQueued = false;

QueuedEvent& queuedEvent(size_t i) {
	return eventQueue[(eventQueueHead + i) % kEventQueueSize];
}

void queueEvent(QueuedEvent event) {
	queuedEvent(eventQueueCount++) = event;
}

/// Whether a press on (x, y) plays notes at the velocity it was pressed with, in the UI it's going to: keyboard view's
/// main pads (in a layout that uses it), and the audition pads in clip and automation view. Only these are measured.
bool padUsesVelocity(int32_t x, int32_t y) {
	UI* ui = getCurrentUI();
	if (ui == &keyboardScreen) {
		return keyboardScreen.padUsesVelocity(x, y);
	}
	if (ui == &micVelocityCalibration) {
		return micVelocityCalibration.measuresPad(x, y);
	}
	if (x == kDisplayWidth + 1) {
		return ui == &instrumentClipView
		       || (ui == &automationView && getCurrentClip() != nullptr
		           && getCurrentClip()->type == ClipType::INSTRUMENT);
	}
	return false;
}

/// Whether an edge has to wait in the queue: a press to be measured, or the release of a pad whose press is waiting
bool mustQueue(PIC::Response value, int32_t velocity) {
	if (!Pad::isPad(util::to_underlying(value))) {
		return false;
	}
	if (velocity != 0) {
		auto const p = Pad(util::to_underlying(value));
		return velocity == USE_DEFAULT_VELOCITY && deluge::mic_velocity::active() && padUsesVelocity(p.x, p.y);
	}
	for (size_t i = 0; i < eventQueueCount; i++) {
		if (queuedEvent(i).value == value) {
			return true;
		}
	}
	return false;
}

/// The press at the front is waiting for its thump: come back for it shortly, rather than at the next 5 ms tick
void retryWhenThumpIsDue() {
	if (micVelocityRetryQueued) {
		return;
	}
	micVelocityRetryQueued = true;
	addConditionalTask(
	    []() {
		    micVelocityRetryQueued = false;
		    readButtonsAndPadsOnce();
	    },
	    buttonsAndPadsTaskPriority, deluge::mic_velocity::retryDue, "mic velocity wait", RESOURCE_NONE);
}

/// Sends on what's queued, in order, until a press has to wait for its thump (or the card routine has to finish)
bool sendQueuedEvents() {
	bool sentAny = false;
	while (eventQueueCount > 0) {
		QueuedEvent& event = queuedEvent(0);
		if (event.value == PIC::Response::NO_PRESSES_HAPPENING) {
			if (sdRoutineLock) {
				waitingForSDRoutineToEnd = true;
				return sentAny;
			}
			matrixDriver.noPressesHappening(sdRoutineLock);
			Buttons::noPressesHappening(sdRoutineLock);
		}
		else {
			if (!event.measured) {
				auto const p = Pad(util::to_underlying(event.value));
				auto const measured = deluge::mic_velocity::velocityForPress(p.x, p.y, event.arrived);
				if (measured.wait) { // Its thump is still rising
					retryWhenThumpIsDue();
					return sentAny;
				}
				event.velocity = measured.velocity;
				event.measured = true; // So if the card routine hands it back, it keeps its velocity
			}
			if (sendPadOrButton(event.value, event.velocity) == ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE) {
				waitingForSDRoutineToEnd = true;
				return sentAny;
			}
		}
		eventQueueHead = (eventQueueHead + 1) % kEventQueueSize;
		eventQueueCount--;
		sentAny = true;
	}
	return sentAny;
}

/// While mic velocity is measuring (or has presses still queued): read everything that's arrived, so each press is
/// stamped as close to its arrival as possible. Presses that need velocity are queued; the rest go on at once.
bool readButtonsAndPadsMeasuring() {
	bool anything = sendQueuedEvents();
	while (!waitingForSDRoutineToEnd) {
		PIC::Response value{0};
		if (!uartGetChar(UART_ITEM_PIC, (char*)&value)) {
			break;
		}
		anything = true;
		if (value < PIC::kPadAndButtonMessagesEnd) {
			// Any pad or button edge counts as activity, press or release alike.
			deluge::hid::display::Screensaver::noteActivity();
			deluge::mic_velocity::noteActivity();

			int32_t const thisPadPressIsOn = nextPadPressIsOn;
			nextPadPressIsOn = USE_DEFAULT_VELOCITY;

			if (mustQueue(value, thisPadPressIsOn)) {
				if (eventQueueCount == kEventQueueSize) { // Full (never, really): leave it for later
					nextPadPressIsOn = thisPadPressIsOn;
					uartPutCharBack(UART_ITEM_PIC);
					break;
				}
				queueEvent({.value = value,
				            .velocity = thisPadPressIsOn,
				            .arrived = deluge::mic_velocity::now(),
				            .measured = thisPadPressIsOn == 0});
			}
			else if (sendPadOrButton(value, thisPadPressIsOn) == ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE) {
				nextPadPressIsOn = thisPadPressIsOn;
				uartPutCharBack(UART_ITEM_PIC);
				waitingForSDRoutineToEnd = true;
			}
		}
		else if (value == PIC::Response::NEXT_PAD_OFF) {
			nextPadPressIsOn = false;
		}
		else if (value == PIC::Response::NO_PRESSES_HAPPENING) {
			// The safety net that releases any pad the firmware still thinks is held (see the unqueued path below).
			// Behind any queued presses, or it would come before them.
			if (eventQueueCount > 0 && eventQueueCount < kEventQueueSize) {
				queueEvent({.value = value, .velocity = 0, .arrived = 0, .measured = true});
			}
			else if (sdRoutineLock) {
				uartPutCharBack(UART_ITEM_PIC);
				waitingForSDRoutineToEnd = true;
			}
			else {
				matrixDriver.noPressesHappening(sdRoutineLock);
				Buttons::noPressesHappening(sdRoutineLock);
			}
		}
		else if (util::to_underlying(value) == oledWaitingForMessage && deluge::hid::display::have_oled_screen) {
			oledAcknowledgementReceived(util::to_underlying(value));
		}
	}
	// A press whose thump is already in goes on now, not at the next read
	sendQueuedEvents();
	return anything;
}

/// One event at a time, straight from the PIC (when mic velocity isn't measuring)
bool readButtonsAndPadsUnqueued() {
	PIC::Response value{0};
	bool anything = uartGetChar(UART_ITEM_PIC, (char*)&value);
	if (anything) {

		if (value < PIC::kPadAndButtonMessagesEnd) {

			// Any pad or button edge counts as activity, press or release alike.
			deluge::hid::display::Screensaver::noteActivity();

			int32_t thisPadPressIsOn = nextPadPressIsOn;
			nextPadPressIsOn = USE_DEFAULT_VELOCITY;

			ActionResult result = sendPadOrButton(value, thisPadPressIsOn);

			if (result == ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE) {
				nextPadPressIsOn = thisPadPressIsOn;
				D_PRINTLN("putCharBack ---------");
				uartPutCharBack(UART_ITEM_PIC);
				waitingForSDRoutineToEnd = true;
				return false;
			}
		}
		else if (value == PIC::Response::NEXT_PAD_OFF) {
			nextPadPressIsOn = false;
		}

		// "No presses happening" message
		else if (value == PIC::Response::NO_PRESSES_HAPPENING) {
			// This is the safety net that releases any pad the firmware still thinks is held (e.g. because a
			// release event was lost under load). It must not be dropped while the SD routine holds the lock -
			// otherwise stuck notes persist until the pad is pressed again (see issue #3168). Defer it, exactly
			// like pad/button events above, so it runs once the routine ends.
			if (sdRoutineLock) {
				uartPutCharBack(UART_ITEM_PIC);
				waitingForSDRoutineToEnd = true;
				return false;
			}
			matrixDriver.noPressesHappening(sdRoutineLock);
			Buttons::noPressesHappening(sdRoutineLock);
		}
		else if (util::to_underlying(value) == oledWaitingForMessage && deluge::hid::display::have_oled_screen) {
			oledAcknowledgementReceived(util::to_underlying(value));
		}
	}
	return anything;
}

bool readButtonsAndPads() {

	if (!usbInitializationPeriodComplete && (int32_t)(AudioEngine::audioSampleTimer - timeUSBInitializationEnds) >= 0) {
		usbInitializationPeriodComplete = 1;
	}

	/*
	if (!inSDRoutine && !closedPeripheral && !anythingInitiallyAttachedAsUSBHost && AudioEngine::audioSampleTimer >=
	(44100 << 1)) { D_PRINTLN("closing peripheral"); closeUSBPeripheral(); D_PRINTLN("switching back to host");
	    openUSBHost();
	    closedPeripheral = true;
	}
	*/

	if (waitingForSDRoutineToEnd) {
		if (sdRoutineLock) {
			return false;
		}
		D_PRINTLN("got to end of sd routine");
		waitingForSDRoutineToEnd = false;
	}

	// Queued presses still go on (unmeasured) if mic velocity stops
	bool const anything = (deluge::mic_velocity::active() || eventQueueCount > 0) ? readButtonsAndPadsMeasuring()
	                                                                              : readButtonsAndPadsUnqueued();

	if (!sdRoutineLock && Buttons::shiftHasChanged()
	    && runtimeFeatureSettings.get(RuntimeFeatureSettingType::LightShiftLed) == RuntimeFeatureStateToggle::On) {
		indicator_leds::setLedState(indicator_leds::LED::SHIFT, Buttons::isShiftButtonPressed());
	}

	return anything;
}
void readButtonsAndPadsOnce() {
	// returns a bool: this is just a type wrapper
	readButtonsAndPads();
}

void setUIForLoadedSong(Song* song) {

	UI* newUI;
	Clip* currentClip = song->getCurrentClip();
	// If in a Clip-minder view
	if (currentClip && song->inClipMinderViewOnLoad) {
		if (currentClip->onAutomationClipView) {
			newUI = &automationView;
		}
		else if (currentClip->type == ClipType::INSTRUMENT) {
			if (((InstrumentClip*)currentClip)->onKeyboardScreen) {
				newUI = &keyboardScreen;
			}
			else {
				newUI = &instrumentClipView;
			}
		}
		else {
			newUI = &audioClipView;
		}
	}

	// Otherwise we're in session or arranger view
	else {
		if (song->lastClipInstanceEnteredStartPos != -1) {
			newUI = &arrangerView;
		}
		else {
			newUI = &sessionView;
		}
	}

	setRootUILowLevel(newUI);

	getCurrentUI()->opened();
	if (display->haveOLED()) {
		renderUIsForOled();
	}
}

PLACE_SDRAM_TEXT void setupBlankSong() {
	void* songMemory = GeneralMemoryAllocator::get().allocMaxSpeed(sizeof(Song));
	if (songMemory == nullptr) {
		// No RAM for even a blank Song. This is the last-resort fallback (we get here when we have no song at all), so
		// there's nothing left to do but fail loudly with a code rather than placement-new a Song into a null pointer.
		FREEZE_WITH_ERROR("E454");
		return;
	}
	preLoadedSong = new (songMemory) Song();

	preLoadedSong->paramManager.setupUnpatched(); // TODO: error checking
	GlobalEffectable::initParams(&preLoadedSong->paramManager);
	preLoadedSong->setupDefault();

	setRootUILowLevel(&instrumentClipView); // Prevents crash. (Wait, I'd like to know more about what crash...)
	preLoadedSong->ensureAtLeastOneSessionClip();

	currentSong = preLoadedSong;
	preLoadedSong = nullptr;

	AudioEngine::getReverbParamsFromSong(currentSong);

	setUIForLoadedSong(currentSong);
	AudioEngine::mustUpdateReverbParamsBeforeNextRender = true;
}

/// Can only happen after settings, which includes default settings, have been read
PLACE_SDRAM_TEXT void setupStartupSong() {

	auto startupSongMode = FlashStorage::defaultStartupSongMode;
	auto defaultSongFullPath = "SONGS/DEFAULT.XML";
	auto filename =
	    startupSongMode == StartupSongMode::TEMPLATE ? defaultSongFullPath : runtimeFeatureSettings.getStartupSong();

	// Recovery: if an unsaved song was left behind (power loss), load it INSTEAD of the normal startup
	// song, through this exact same proven path so it inherits the crash-protection canary below.
	// Presence of the file means unsaved work existed (a Save deletes it).
	bool recoveringUnsavedSong = StorageManager::fileExists("SYSTEM/RECOVER.XML");
	if (recoveringUnsavedSong) {
		filename = "SYSTEM/RECOVER.XML";
		startupSongMode = StartupSongMode::LASTOPENED; // force the load path (not TEMPLATE/BLANK)
	}

	String failSafePath;
	failSafePath.concatenate("SONGS/__STARTUP_OFF_CHECK_");
	auto size = strlen(filename) + 1;
	// The messages we show to the user are mostly plain language, but
	// for non-user facing errors we use codes. All messages are < 20 chars.
	if (size > 2048) {
		display->consoleText("Startup path too long");
		return;
	}

	char replaced[sizeof(char) * strlen(filename) + 1]; // +1 for NULL terminator
	replace_char(replaced, filename, '/', '_');
	failSafePath.concatenate(replaced);

	if (StorageManager::fileExists(failSafePath.get())) {
		// canary exists, previous boot failed?
		display->consoleText("Startup fault F1");
		return; // no cleanup, keep canary!
	}
	switch (startupSongMode) {
	case StartupSongMode::TEMPLATE: {
		if (!StorageManager::fileExists(defaultSongFullPath)) {
			display->consoleText("Creating template");
			currentSong->writeTemplateSong(defaultSongFullPath);
		}
	}
		[[fallthrough]];
	case StartupSongMode::LASTOPENED:
		[[fallthrough]];
	case StartupSongMode::LASTSAVED: {
		// Create canary
		FIL f;
		if (f_open(&f, failSafePath.get(), FA_CREATE_ALWAYS | FA_WRITE) == FR_OK) {
			f_close(&f);
		}
		else {
			// Could not create canary, not a user-facing error so code is fine.
			// We're going to skip the startup song to avoid any issues.
			display->consoleText("Startup fault F2");
			return; // no canary, no cleanup
		}
		// Handle missing song
		if (!StorageManager::fileExists(filename)) {
			if (startupSongMode == StartupSongMode::TEMPLATE) {
				// we tried to create it earlier, but didn't happen?
				display->consoleText("Startup fault F3");
				// cleanup, this wasn't a crash
				f_unlink(failSafePath.get());
				return;
			}
			display->consoleText("Song missing");
			// user didn't ask for the template, but if it exists let's use it instead
			if (StorageManager::fileExists(defaultSongFullPath)) {
				display->consoleText("Using template");
				filename = defaultSongFullPath;
				startupSongMode = StartupSongMode::TEMPLATE;
			}
			else {
				// cleanup, this wasn't a crash
				f_unlink(failSafePath.get());
				return;
			}
		}
		// Load song, if we got this far!
		currentSong->setSongFullPath(filename);
		if (openUI(&loadSongUI)) {
			loadSongUI.performLoad();
			if (startupSongMode == StartupSongMode::TEMPLATE) {
				// Wipe the name so the Save action asks you for a new song
				currentSong->name.clear();
			}
			if (recoveringUnsavedSong) {
				// Tell the user, don't do it silently. (Keep the file: it stays until a Save clears it,
				// so a second power flip before saving still recovers.)
				display->consoleText("Recovered unsaved song");
				// The song was loaded from SYSTEM/RECOVER.XML, so the Deluge would otherwise name it
				// "RECOVER" and save it into SYSTEM/. Clear the name (so Save asks for a real name) and
				// point it at SONGS/, so the recovered jam saves like any normal song, no "RECOVER" dupes.
				currentSong->name.clear();
				currentSong->dirPath.set("SONGS");
			}
		}
		else {
			// what just failed??
			display->consoleText("Startup fault F4");
		}
		// ...but we got this far, cleanup
		f_unlink(failSafePath.get());
	} break;
	case StartupSongMode::BLANK:
		[[fallthrough]];
	default:
		return;
	}
}

void setupOLED() {
	// delayMS(10);

	// Set up 8-bit
	RSPI0.SPDCR = 0x20u;               // 8-bit
	RSPI0.SPCMD0 = 0b0000011100000010; // 8-bit
	RSPI0.SPBFCR.BYTE = 0b01100000;    // 0b00100000;

	PIC::setDCLow();
	PIC::enableOLED();
	PIC::selectOLED();
	PIC::flush();

	delayMS(5);

	oledMainInit();

	// delayMS(5);

	PIC::deselectOLED();
	PIC::flush();
}

extern "C" void usb_pstd_pcd_task(void);
extern "C" void usb_cstd_usb_task(void);

extern "C" volatile uint32_t usbLock;

extern "C" void usb_main_host(void);

void registerTasks() {
	// addRepeatingTask arguments are:
	//
	// - priority (lower = more important)
	// - min time between calls
	// - target time between calls
	// - max time between calls
	//
	// Scheduling algorithm is in chooseBestTask(), briefly:
	// - keep track of average time a task takes
	// - run the least important task that can finish before
	//   a more important task needs to start
	//
	// Explicit gaps at 10, 20, 30, 40 for dynamic tasks.
	//
	// p++ for priorities, so we can be sure the lexical order
	// here is always priority order.

	// 0-9: High priority (10 for dyn tasks)
	uint8_t p = 0;
	AudioEngine::routine_task_id = addRepeatingTask(&(AudioEngine::routine_task), p++, 8 / 44100., 64 / 44100.,
	                                                128 / 44100., "audio  routine", RESOURCE_NONE);
	addRepeatingTask(MidiEngine::check_incoming_usb, p++, 0.0005, 0.0005, 0.001, "check usb midi", RESOURCE_USB);

	// Polling both phases catches slow B-only transitions; A-edge IRQs still capture fast movement promptly.
	encoders::EncoderTaskID = addRepeatingTask(&(encoders::interpretEncodersTask), p++, 0.001, 0.001, 0.002,
	                                           "interpret encoders fast", RESOURCE_NONE);
	// formerly part of audio routine, updates midi and clock
	addRepeatingTask([]() { playbackHandler.routine(); }, p++, 0.0005, 0.001, 0.002, "playback routine", RESOURCE_NONE);
	midiEngine.routine_task_id = addRepeatingTask([]() { playbackHandler.midiRoutine(); }, p++, 0.0005, 0.001, 0.002,
	                                              "midi routine", RESOURCE_SD | RESOURCE_USB);
	if (hid::display::have_oled_screen) {
		// This releases the shared SPI bus for CV, so service requests, acknowledgements
		// and settling deadlines ahead of UI work. UART writes stay in task context.
		addRepeatingTask(
		    []() {
			    oledRoutine();
			    PIC::flush();
		    },
		    p++, 0.0005, 0.0005, 0.001, "OLED/CV handshake", RESOURCE_NONE);
	}
	addRepeatingTask([]() { audioFileManager.loadAnyEnqueuedClusters(false); }, p++, 0.0001, 0.0001, 0.0002,
	                 "load clusters", RESOURCE_NONE);
	// handles sd card recorders
	// named "slow" but isn't actually, it handles audio recording setup
	addRepeatingTask(&AudioEngine::slowRoutine, p++, 0.001, 0.005, 0.05, "audio slow", RESOURCE_NONE);
	buttonsAndPadsTaskPriority = p;
	addRepeatingTask(&(readButtonsAndPadsOnce), p++, 0.005, 0.005, 0.01, "buttons and pads", RESOURCE_NONE);

	// 11-19: Medium priority (20 for dyn tasks)
	p = 11;

	// 30 Hz update desired?
	addRepeatingTask(&doAnyPendingUIRendering, p++, 0.01, 0.01, 0.03, "pending UI", RESOURCE_NONE);

	// Check for and handle queued SysEx traffic
	addRepeatingTask([]() { smSysex::handleNextSysEx(); }, p++, 0.0002, 0.0002, 0.01, "Handle pending SysEx traffic.",
	                 RESOURCE_SD);

	// 21-29: Low priority (30 for dyn tasks)
	p = 21;
	// these ones are actually "slow" -> file manager just checks if an sd card has been inserted, audio recorder checks
	// if recordings are finished
	addRepeatingTask([]() { audioFileManager.slowRoutine(); }, p++, 0.1, 0.1, 0.2, "audio file slow", RESOURCE_SD);
	// Needs the SD resources: it can call finishRecording(), which frees the SampleRecorder, and that must not happen
	// while the card routine is part-way through using it.
	addRepeatingTask([]() { audioRecorder.slowRoutine(); }, p++, 0.01, 0.09, 0.1, "audio recorder slow",
	                 RESOURCE_SD | RESOURCE_SD_ROUTINE);
	// formerly part of cluster loading (why? no idea), actions undo/redo midi commands
	addRepeatingTask([]() { playbackHandler.slowRoutine(); }, p++, 0.01, 0.09, 0.1, "playback slow routine",
	                 RESOURCE_SD);
	// Autosave/recovery: if the song changed, the card is free, and we're NOT playing, write the
	// recovery file. Card-safe (RESOURCE_SD_ROUTINE) and never during playback, so it can't glitch
	// live audio.
	addRepeatingTask(
	    []() {
		    if (songNeedsRecoverySave && !currentlyAccessingCard && !playbackHandler.isEitherClockActive()) {
			    songNeedsRecoverySave = false;
			    StorageManager::writeRecoveryFile();
		    }
	    },
	    p++, 0.5, 2.0, 10.0, "autosave recovery", RESOURCE_SD_ROUTINE);
	// 31-39: Idle priority (40 for dyn tasks)
	p = 31;
	addRepeatingTask(&(PIC::flush), p++, 0.001, 0.001, 0.02, "PIC flush", RESOURCE_NONE);
	// needs to be called very frequently,
	// handles animations and checks on the timers for any infrequent actions
	// long term this should probably be made into an idle task
	addRepeatingTask([]() { uiTimerManager.routine(); }, p++, 0.0001, 0.0007, 0.01, "ui routine", RESOURCE_NONE);

	// addRepeatingTask([]() { AudioEngine::routineWithClusterLoading(true); }, 0, 1 / 44100., 16 / 44100., 32 / 44100.,
	// true); addRepeatingTask(&(AudioEngine::routine), 0, 16 / 44100., 64 / 44100., true);
}
void mainLoop() {
	while (1) {

		uiTimerManager.routine();

		// Flush stuff - we just have to do this, regularly
		if (hid::display::have_oled_screen) {
			oledRoutine();
		}
		PIC::flush();

		AudioEngine::routineWithClusterLoading(true);

		int32_t count = 0;
		while (readButtonsAndPads() && count < 16) {
			if (!(count & 3)) {
				AudioEngine::routineWithClusterLoading(true);
			}
			count++;
		}

		bool anything = encoders::interpretEncoders();
		if (anything) {
			AudioEngine::routineWithClusterLoading(true);
		}

		doAnyPendingUIRendering();

		AudioEngine::routineWithClusterLoading(true);

		// Only actually needs calling a couple of times per second, but we can't put it in uiTimerManager cos that gets
		// called in card routine
		audioFileManager.slowRoutine();
		AudioEngine::slowRoutine();

		audioRecorder.slowRoutine();
	}
}
// Boot only: sets everything up, then enters the task manager, which runs from internal RAM.
extern "C" PLACE_SDRAM_TEXT int32_t deluge_main(void) {
	// Piggyback off of bootloader DMA setup.
	uint32_t oledSPIDMAConfig = (0b1101000 | (OLED_SPI_DMA_CHANNEL & 7));
	bool have_oled = ((DMACn(OLED_SPI_DMA_CHANNEL).CHCFG_n & oledSPIDMAConfig) == oledSPIDMAConfig);

	// Give the PIC some startup instructions
	if (have_oled) {
		PIC::enableOLED();
	}

	PIC::setDebounce(20); // Set debounce time (mS) to...

	PadLEDs::setRefreshTime(23);
	PIC::setMinInterruptInterval(8);
	PIC::setFlashLength(6);

	PIC::setUARTSpeed();
	PIC::flush();

	functionsInit();

	currentPlaybackMode = &session;

	setOutputState(BATTERY_LED.port, BATTERY_LED.pin, 1); // Switch it off (1 is off for open-drain)
	setPinAsOutput(BATTERY_LED.port, BATTERY_LED.pin);    // Battery LED control

	setOutputState(SYNCED_LED.port, SYNCED_LED.pin, 0); // Switch it off
	setPinAsOutput(SYNCED_LED.port, SYNCED_LED.pin);    // Synced LED

	// Codec control
	setPinAsOutput(CODEC.port, CODEC.pin);
	setOutputState(CODEC.port, CODEC.pin, 0); // Switch it off

	// Speaker / amp control
	setPinAsOutput(SPEAKER_ENABLE.port, SPEAKER_ENABLE.pin);
	setOutputState(SPEAKER_ENABLE.port, SPEAKER_ENABLE.pin, 0); // Switch it off

	setPinAsInput(HEADPHONE_DETECT.port, HEADPHONE_DETECT.pin); // Headphone detect
	setPinAsInput(LINE_IN_DETECT.port, LINE_IN_DETECT.pin);     // Line in detect
	setPinAsInput(MIC_DETECT.port, MIC_DETECT.pin);             // Mic detect

	setPinMux(VOLT_SENSE.port, VOLT_SENSE.pin, 1); // Analog input for voltage sense

	// Trigger clock input
	setPinMux(ANALOG_CLOCK_IN.port, ANALOG_CLOCK_IN.pin, 2);

	// Line out detect pins
	setPinAsInput(LINE_OUT_DETECT_L.port, LINE_OUT_DETECT_L.pin);
	setPinAsInput(LINE_OUT_DETECT_R.port, LINE_OUT_DETECT_R.pin);

	// SPI for CV / OLED
	R_RSPI_Create(SPI_CHANNEL_CV,
	              have_oled ? 4000000 // We used to use 10MHz, which is what the OEL9M0087-W-E OLED datasheet specified
	                                  // (well, 100ns). But as of the 2026 batch of OLEDs, despite them being the same
	                                  // model, 8.5MHz and higher causes glitching. 4MHz appears safe.
	                        : 30000000,
	              0, 32);
	R_RSPI_Start(SPI_CHANNEL_CV);
	setPinMux(SPI_CLK.port, SPI_CLK.pin, 3);   // CLK
	setPinMux(SPI_MOSI.port, SPI_MOSI.pin, 3); // MOSI

	if (have_oled) {
		// If OLED sharing SPI channel, have to manually control SSL pin.
		setOutputState(SPI_SSL.port, SPI_SSL.pin, true);
		setPinAsOutput(SPI_SSL.port, SPI_SSL.pin);

		setupSPIInterrupts();
		oledDMAInit();
		setupOLED(); // Set up OLED now
		display = new deluge::hid::display::OLED;
	}
	else {
		setPinMux(SPI_SSL.port, SPI_SSL.pin, 3); // SSL
		display = new deluge::hid::display::SevenSegment;
	}
	// remember the physical display type
	deluge::hid::display::have_oled_screen = have_oled;

	// Setup audio output on SSI0
	ssiInit(0, 1);

#if RECORD_TEST_MODE == 1
	makeTestRecording();
#endif

	encoders::init();

#if TEST_GENERAL_MEMORY_ALLOCATION
	GeneralMemoryAllocator::get().test();
#endif

	init_crc_table();

	// Setup for gate output
	cvEngine.init();

	// Wait for PIC Uart to flush out. Could this help Ron R with his Deluge sometimes not booting? (No probably wasn't
	// that.) Otherwise didn't seem necessary.
	PIC::waitForFlush();

	PIC::setupForPads();
	setOutputState(CODEC.port, CODEC.pin, 1); // Enable codec

	AudioEngine::init();

	audioFileManager.init();

	// Setup SPIBSC. Crucial that this only be done now once everything else is running, because I've injected graphics
	// and audio routines into the SPIBSC wait routines, so that has to be running
	setPinMux(4, 2, 2);
	setPinMux(4, 3, 2);
	setPinMux(4, 4, 2);
	setPinMux(4, 5, 2);
	setPinMux(4, 6, 2);
	setPinMux(4, 7, 2);
	initSPIBSC(); // This will run the audio routine! Ideally, have external RAM set up by now.

	PIC::requestFirmwareVersion(); // Request PIC firmware version
	PIC::resendButtonStates();     // Tell PIC to re-send button states
	PIC::flush();

	// Check if the user is holding down the select knob to do a factory reset
	bool readingFirmwareVersion = false;
	bool otherButtonsOrEvents = false;

	PIC::read(0x8000, [&readingFirmwareVersion, &otherButtonsOrEvents](auto response) {
		if (readingFirmwareVersion) {
			readingFirmwareVersion = false;
			uint8_t value = util::to_underlying(response);
			picFirmwareVersion = value & 127;
			picSaysOLEDPresent = value & 128;
			D_PRINTLN("PIC firmware version reported: %s", value);
			return 0;
		}

		using enum PIC::Response;
		switch (response) {
		case FIRMWARE_VERSION_NEXT:
			readingFirmwareVersion = true;
			return 0;

		case RESET_SETTINGS:
			if (!otherButtonsOrEvents) {
				Deluge::factoryReset();
			}
			return 0;

		case UNKNOWN_BREAK:
			return 1;

		case UNKNOWN_BOOT_RESPONSE: // value 129. Happens every boot. If you know what this is, please rename!
			return 0;

		default:
			if (response >= UNKNOWN_OLED_RELATED_COMMAND && response <= SET_DC_HIGH) {
				// OLED D/C low ack
				return 0;
			}
			// If any hint of another button being held, don't do anything.
			otherButtonsOrEvents = true;
			return 0;
		}
	});

	FlashStorage::readSettings();

	runtimeFeatureSettings.init();

	if (runtimeFeatureSettings.get(RuntimeFeatureSettingType::EmulatedDisplay)
	    == RuntimeFeatureStateEmulatedDisplay::OnBoot) {
		deluge::hid::display::swapDisplayType();
	}

	usbLock = 1;
	openUSBHost();

	// If nothing was plugged in to us as host, we'll go peripheral
	// Ideally I'd like to repeatedly switch between host and peripheral mode anytime there's no USB connection.
	// To do that, I'd really need to know at any point in time whether the user had just made a connection, just then,
	// that hadn't fully initialized yet. I think I sorta have that for host, but not for peripheral yet.
	if (!anythingInitiallyAttachedAsUSBHost) {
		D_PRINTLN("switching from host to peripheral");
		closeUSBHost();
		openUSBPeripheral();
	}

	usbLock = 0;

	// Hopefully we can read these files now
	runtimeFeatureSettings.readSettingsFromFile();
	deluge::mic_velocity::readSettings();
	deluge::hid::display::oled_canvas::Canvas::roundedCornersEnabled =
	    runtimeFeatureSettings.isOn(RuntimeFeatureSettingType::RoundedCorners);
	MIDIDeviceManager::readDevicesFromFile();
	midiFollow.readDefaultsFromFile();
	PadLEDs::setBrightnessLevel(FlashStorage::defaultPadBrightness);
	setupBlankSong(); // we always need to do this
	addConditionalTask(setupStartupSong, 100, isCardReady, "load startup song", RESOURCE_SD | RESOURCE_SD_ROUTINE);

#ifdef TEST_VECTOR
	NoteVector noteVector;
	noteVector.test();
#endif

#ifdef TEST_VECTOR_SEARCH_MULTIPLE
	NoteVector noteVector;
	noteVector.testSearchMultiple();
#endif

#ifdef TEST_VECTOR_DUPLICATES
	NoteVector noteVector;
	noteVector.testDuplicates();
#endif

#ifdef TEST_SD_WRITE

	FIL fil; // File object
	FATFS fs;
	DIR dp;
	FRESULT result; //	 FatFs return code
	int32_t sdTotalBytesWritten;

	int32_t count = 0;

	while (true) {

		display->setTextAsNumber(count);

		int32_t fileNumber = (uint32_t)getNoise() % 10000;
		int32_t fileSize = (uint32_t)getNoise() % 1000000;

		char fileName[20];
		strcpy(fineName, "TEST/") intToString(fileNumber, &fileName[5], 4);
		strcat(fileName, ".TXT");

		result = f_open(&fil, fileName, FA_CREATE_ALWAYS | FA_WRITE);
		if (result) {
			display->setText("AAAA");
			while (1) {}
		}

		sdTotalBytesWritten = 0;

		while (sdTotalBytesWritten < fileSize) {
			UINT bytesWritten = 0;
			result = f_write(&fil, &miscStringBuffer, 256, &bytesWritten);

			if (bytesWritten != 256) {
				display->setText("BBBB");
				while (1) {}
			}

			sdTotalBytesWritten += 256;
		}

		f_close(&fil);

		count++;
	}
#endif

	inputRoutine();

	uiTimerManager.setTimer(TimerName::GRAPHICS_ROUTINE, 50);

	D_PRINTLN("going into main loop");
	// Long after resetprg.c has used the BSC to set up SDRAM, which shares this mapping
	L2CacheMapRegistersAsDevice();
	// Stealables are mostly streamed sample data, which L2 gains little from, and DMA writes Clusters there, which
	// would otherwise need slow L2 maintenance. Before unlocking, so L2 isn't holding any of it.
	L2CacheMapRangeInnerOnly(GeneralMemoryAllocator::get().stealableSectionsStart,
	                         GeneralMemoryAllocator::get().stealableSectionsEnd);
	L2CacheUnlockData();
	sdRoutineLock = false; // Allow SD routine to start happening

	// Settings have been read and the UI is up: start the idle countdown.
	if (hid::display::have_oled_screen) {
		deluge::hid::display::Screensaver::settingsChanged();
	}

#ifdef USE_TASK_MANAGER
	registerTasks();
	startTaskManager();
#else
	mainLoop();
#endif
	return 0;
}

extern "C" void logAudioAction(char const* string) {
	AudioEngine::logAction(string);
}

extern "C" bool yieldingRoutineWithTimeoutForSD(RunCondition until, double timeoutSeconds) {
	if (intc_func_active != 0) {
		return false;
	}
	auto timeNow = getSystemTime();
	// We lock this to prevent multiple entry. Otherwise we could get SD -> routineForSD() -> AudioEngine::routine() ->
	// USB -> routineForSD()
	if (sdRoutineLock) {
		// busy wait - matches running sdroutine in a loop while checking for condition
		while (!until()) {
			if (getSystemTime() > timeNow + timeoutSeconds) {
				return false;
			}
		}
		return true;
	}
	sdRoutineLock = true;
	bool ret = yieldWithTimeout(until, timeoutSeconds);
	sdRoutineLock = false;
	return ret;
}

extern "C" void yieldingRoutineForSD(RunCondition until) {
	if (intc_func_active != 0) {
		return;
	}

	// We lock this to prevent multiple entry. Otherwise we could get SD -> routineForSD() -> AudioEngine::routine() ->
	// USB -> routineForSD()
	if (sdRoutineLock) {
		// busy wait - matches running sdroutine in a loop while checking for condition
		while (!until()) {
			asm volatile("nop");
		}
		return;
	}
	sdRoutineLock = true;
	yield(until);
	sdRoutineLock = false;
}
enum class UIStage { oled, readEnc, readButtons };

/// this function is used as a busy wait loop for long SD reads, and while swapping songs
extern "C" void routineForSD(void) {

	if (intc_func_active != 0) {
		return;
	}

	// We lock this to prevent multiple entry. Otherwise we could get SD -> routineForSD() -> AudioEngine::routine()
	// -> USB -> routineForSD()
	if (sdRoutineLock) {
		return;
	}

	sdRoutineLock = true;
	static UIStage step = UIStage::oled;
	AudioEngine::logAction("from routineForSD()");
	// process audio
	AudioEngine::runRoutine();
#ifdef USE_TASK_MANAGER // if using task manager, midi and analog clock are processed separately from audio
	// process midi clock
	playbackHandler.midiRoutine();
	// process analog clock
	playbackHandler.routine();
#endif
	switch (step) {
	case UIStage::oled:
		if (display->haveOLED()) {
			oledRoutine();
		}
		PIC::flush();
		step = UIStage::readEnc;
		break;
	case UIStage::readEnc:
		encoders::interpretEncoders(true);
		step = UIStage::readButtons;
		break;
	case UIStage::readButtons:
		readButtonsAndPads();
		step = UIStage::oled;
		break;
	}
	sdRoutineLock = false;
}

extern "C" void sdCardInserted(void) {
}

extern "C" void sdCardEjected(void) {
	audioFileManager.setCardEjected();
}

extern "C" void loadAnyEnqueuedClustersRoutine() {
	audioFileManager.loadAnyEnqueuedClusters();
}

extern "C" void setNumeric(char* text) {
	display->setText(text);
}

extern "C" void setNumericNumber(int32_t number) {
	display->setTextAsNumber(number);
}

extern "C" void routineWithClusterLoading() {
	// Sean: don't use YieldToAudio here to be safe
	AudioEngine::routineWithClusterLoading();
}

void deleteOldSongBeforeLoadingNew() {

	currentSong->stopAllAuditioning();

	AudioEngine::killAllVoices(true); // Need to do this now that we're not bothering getting the old Song's
	                                  // Instruments detached and everything on delete

	view.activeModControllableModelStack.modControllable = nullptr;
	view.activeModControllableModelStack.setTimelineCounter(nullptr);
	view.activeModControllableModelStack.paramManager = nullptr;

	Song* toDelete = currentSong;
	currentSong = nullptr;
	void* toDealloc = dynamic_cast<void*>(toDelete);
	toDelete->~Song();
	delugeDealloc(toDelete);
}
