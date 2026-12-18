/*
 * Copyright © 2024-2025 Owlet Records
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
#include "dsp/compressor/multiband.h"
#include "gui/menu_item/horizontal_menu.h"
#include "gui/ui/sound_editor.h"
#include "gui/ui/ui.h"
#include "gui/ui_timer_manager.h"
#include "hid/display/oled.h"
#include "model/mod_controllable/mod_controllable_audio.h"

namespace deluge::gui::menu_item::submenu {

/// The compressor's horizontal menu. In DOTT mode it draws a meter in the title bar, refreshed by a timer:
/// for each of the low, mid and high bands an output level bar and a gain change bar (up from the middle for upward
/// compression, down for downward), a dot over a band clipping its soft clip, then the output level and a clip dot.
class CompressorHorizontalMenu final : public HorizontalMenu {
public:
	using HorizontalMenu::HorizontalMenu;

	static constexpr int32_t kMeterRefreshMs = 100;

	void beginSession(MenuItem* navigatedBackwardFrom) override {
		HorizontalMenu::beginSession(navigatedBackwardFrom);
		meterRunning_ = display->haveOLED();
		if (meterRunning_) {
			uiTimerManager.setTimer(TimerName::UI_SPECIFIC, kMeterRefreshMs);
		}
	}

	void endSession() override {
		if (meterRunning_) {
			uiTimerManager.unsetTimer(TimerName::UI_SPECIFIC);
			meterRunning_ = false;
		}
		HorizontalMenu::endSession();
	}

	void renderOLED() override {
		HorizontalMenu::renderOLED();
		if (meterRunning_ && meterApplies() && !hid::display::OLED::isPopupPresent()) {
			renderMeter();
		}
	}

	ActionResult timerCallback() override {
		if (!meterRunning_) {
			return ActionResult::DEALT_WITH;
		}
		if (meterApplies()) {
			renderUIsForOled();
		}
		uiTimerManager.setTimer(TimerName::UI_SPECIFIC, kMeterRefreshMs);
		return ActionResult::DEALT_WITH;
	}

private:
	bool meterRunning_ = false;

	static bool meterApplies() {
		return soundEditor.currentModControllable != nullptr
		       && soundEditor.currentModControllable->multibandCompressorOn();
	}

	static void renderMeter() {
		using namespace deluge::hid::display;
		oled_canvas::Canvas& image = OLED::main;
		const dsp::MultibandCompressor& comp = *soundEditor.currentModControllable->multibandCompressor;

		// In the title bar, above its separator line, and left of the page counter
		constexpr int32_t k_meter_height = 10;
		constexpr int32_t k_half_height = k_meter_height / 2;
		constexpr int32_t k_band_gap = 2;
		constexpr int32_t k_meter_width = 20;
		constexpr int32_t k_page_counter_width = 22;
		constexpr int32_t k_meter_x = OLED_MAIN_WIDTH_PIXELS - k_meter_width - k_page_counter_width;
		constexpr int32_t k_meter_y = 6;
		constexpr int32_t k_centre_y = k_meter_y + k_half_height;
		constexpr int32_t k_max_y = k_meter_y + k_meter_height - 1;

		auto draw_level = [&](int32_t x, uint8_t level) {
			const int32_t height = static_cast<int32_t>(level) * k_meter_height / 127;
			for (int32_t dy = 0; dy < height; dy++) {
				image.drawPixel(x, k_max_y - dy);
			}
		};

		int32_t x = k_meter_x;
		for (size_t band = 0; band < dsp::MultibandCompressor::kNumBands; band++) {
			draw_level(x, comp.getBandOutputLevel(band));
			if (comp.isBandSaturating(band)) {
				image.drawPixel(x, k_meter_y);
			}
			// Gain change, up for upward compression and down for downward
			const int32_t change = static_cast<int32_t>(comp.getBandGainReduction(band)) * k_half_height / 127;
			image.drawPixel(x + 1, k_centre_y);
			for (int32_t dy = 1; dy <= std::abs(change); dy++) {
				image.drawPixel(x + 1, change > 0 ? k_centre_y - dy : std::min(k_centre_y + dy, k_max_y));
			}
			x += 2 + k_band_gap;
		}

		// Separator, then the output level two pixels wide
		image.drawPixel(x, k_centre_y - 1);
		image.drawPixel(x, k_centre_y);
		image.drawPixel(x, k_centre_y + 1);
		x += 2;
		draw_level(x, comp.getOutputLevel());
		draw_level(x + 1, comp.getOutputLevel());

		if (comp.isClipping()) {
			image.drawPixel(x + 3, k_meter_y);
			image.drawPixel(x + 4, k_meter_y);
			image.drawPixel(x + 3, k_meter_y + 1);
			image.drawPixel(x + 4, k_meter_y + 1);
		}
		OLED::markChanged();
	}
};

} // namespace deluge::gui::menu_item::submenu
