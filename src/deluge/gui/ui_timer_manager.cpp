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

#include "gui/ui_timer_manager.h"
#include "definitions_cxx.hpp"
#include "gui/ui/shell_host/scale_commands.h"
#include "gui/views/keyboard_root.h"
#include "gui/views/performance_root.h"
#include "gui/views/session_root.h"
#include "hid/display/display.h"
#include "hid/display/oled.h"
#include "hid/display/screensaver.h"
#include "hid/hid_sysex.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "runtime/app_loop.h"
#include "util/functions.h"

#include <algorithm>
#include <cstdint>

#include "libdeluge/control_surface.h"
#include "libdeluge/display.h"
#include "libdeluge/tier.h"
#include "util/misc.h"

UITimerManager uiTimerManager{};
extern void inputRoutine();
extern void batteryLEDBlink();

UITimerManager::UITimerManager() {
	timeNextEvent = 2147483647;
}

void UITimerManager::routine() {
	int32_t timeTilNextEvent = (uint32_t)(timeNextEvent - AudioEngine::audioSampleTimer);
	if (timeTilNextEvent >= 0) {
		requestRun();
		return;
	}

	for (int32_t i = 0; i < util::to_underlying(TimerName::NUM_TIMERS); i++) {
		auto name = static_cast<TimerName>(i);
		auto& timer = timers_[i];
		if (timer.active) {

			int32_t timeTil = (uint32_t)(timer.triggerTime - AudioEngine::audioSampleTimer);
			if (timeTil < 0) {
				timer.active = false;

				switch (name) {

				case TimerName::TAP_TEMPO_SWITCH_OFF:
					playbackHandler.tapTempoAutoSwitchOff();
					break;

				case TimerName::DEFAULT_ROOT_NOTE:
					// The keyboard never arms this timer (its root-note flash was never wired).
					if (getCurrentUI() != &keyboardScreen
					    && getCurrentUI()->getUIContextType() == UIType::INSTRUMENT_CLIP) {
						deluge::gui::shell_host::scale_commands::toggle_root_flash();
					}
					break;

				case TimerName::DISPLAY: {
					auto* oled = static_cast<deluge::hid::display::OLED*>(display);
					oled->timerRoutine();

					break;
				}

				case TimerName::LOADING_ANIMATION: {
					auto* oled = static_cast<deluge::hid::display::OLED*>(display);
					oled->timerRoutine();

					break;
				}

				case TimerName::LED_BLINK:
				case TimerName::LED_BLINK_TYPE_1:
					indicator_leds::ledBlinkTimeout(i - util::to_underlying(TimerName::LED_BLINK));
					break;

				case TimerName::LEVEL_INDICATOR_BLINK:
					indicator_leds::blinkKnobIndicatorLevelTimeout();
					break;

				case TimerName::SELECTED_CLIP_PULSE:
					break; // the session's selected clip pulses from its scene's own timer

				case TimerName::MATRIX_DRIVER:
					PadLEDs::timerRoutine();
					break;

				case TimerName::UI_SPECIFIC:
					getCurrentUI()->timerCallback();
					break;

				case TimerName::BACK_MENU_EXIT:
					getCurrentUI()->exitUI();
					break;

				case TimerName::READ_INPUTS:
					inputRoutine();
					break;

				case TimerName::BATT_LED_BLINK:
					batteryLEDBlink();
					break;

				case TimerName::GRAPHICS_ROUTINE:
					if (deluge_control_pad_output_space() > kNumBytesInColUpdateMessage) {
						getCurrentUI()->graphicsRoutine();
					}
					setTimer(TimerName::GRAPHICS_ROUTINE, 15);
					break;

				case TimerName::OLED_CONSOLE: {
					auto* oled = static_cast<deluge::hid::display::OLED*>(display);
					oled->consoleTimerEvent();
					break;
				}

				case TimerName::OLED_SCROLLING_AND_BLINKING:
					deluge::hid::display::OLED::scrollingAndBlinkingTimerEvent();
					break;

				case TimerName::SCREENSAVER:
					deluge::hid::display::Screensaver::timerEvent();
					break;

				case TimerName::SYSEX_DISPLAY:
					HIDSysex::sendDisplayIfChanged();
					break;

				// explicit fallthrough cases
				case TimerName::METER_INDICATOR_BLINK: // really nothing for this?
				case TimerName::NUM_TIMERS:;
				}
			}
		}
	}

	workOutNextEventTime();
	requestRun();
}

void UITimerManager::setTimer(TimerName which, int32_t ms) {
	setTimerSamples(which, ms * 44);
}

void UITimerManager::setTimerSamples(TimerName which, int32_t samples) {
	auto& timer = getTimer(which);
	timer.triggerTime = AudioEngine::audioSampleTimer + samples;
	timer.active = true;

	int32_t oldTimeTilNextEvent = (uint32_t)(timeNextEvent - AudioEngine::audioSampleTimer);
	if (samples < oldTimeTilNextEvent) {
		timeNextEvent = timer.triggerTime;
		requestRun();
	}
}

void UITimerManager::unsetTimer(TimerName which) {
	getTimer(which).active = false;
	workOutNextEventTime();
	requestRun();
}

void UITimerManager::requestRun() {
	// The render can arm a timer too (its voice-culling alert blinks an LED), and requestAt() is for the interaction
	// tier only. request() is safe from any tier: the job runs next pass and asks for its own deadline then.
	if (deluge_tier_current() != DELUGE_TIER_INTERACTION) {
		deluge::runtime::appLoop.request(jobId);
		return;
	}
	const auto remaining = static_cast<int32_t>(timeNextEvent - AudioEngine::audioSampleTimer);
	deluge::runtime::appLoop.requestAt(jobId, deluge::runtime::nowUs() + uiTimerRunDelayUs(remaining));
}

bool UITimerManager::isTimerSet(TimerName which) {
	return getTimer(which).active;
}

void UITimerManager::workOutNextEventTime() {

	int32_t timeTilNextEvent = 2147483647;

	for (auto& timer : timers_) {
		if (timer.active) {
			timeTilNextEvent =
			    std::min(static_cast<int32_t>(timer.triggerTime) - static_cast<int32_t>(AudioEngine::audioSampleTimer),
			             timeTilNextEvent);
		}
	}

	timeNextEvent = AudioEngine::audioSampleTimer + (uint32_t)timeTilNextEvent;
}
