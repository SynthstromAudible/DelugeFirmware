/*
 * Copyright (c) 2024 Sean Ditny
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
#include "gui/menu_item/integer.h"
#include "gui/ui/sound_editor.h"
#include "hid/display/oled.h"
#include "io/midi/learned_midi.h"
#include "io/midi/midi_device_manager.h"
#include <array>

namespace deluge::gui::menu_item::midi {
class InputChannel : public Integer {
public:
	using Integer::Integer;

	void readCurrentValue() override {
		// Older transpose assignments can carry a CC or program-change offset in the channel.
		int channel = input().channelOrZone;
		this->setValue(channel == MIDI_CHANNEL_NONE ? channel : channel % NUM_CHANNELS);
	}
	void writeCurrentValue() override { input().channelOrZone = this->getValue(); }
	[[nodiscard]] int32_t getMaxValue() const override { return NUM_CHANNELS; }
	bool allowsLearnMode() override { return true; }

	void drawInteger(int32_t /*textWidth*/, int32_t /*textHeight*/, int32_t /*yPixel*/) override {
		deluge::hid::display::oled_canvas::Canvas& canvas = hid::display::OLED::main;

		int y_pixel = 20;

		auto differentiation = MIDIDeviceManager::differentiatingInputsByDevice
		                           ? l10n::String::STRING_FOR_INPUT_DIFFERENTIATION_ON
		                           : l10n::String::STRING_FOR_INPUT_DIFFERENTIATION_OFF;
		canvas.drawString(l10n::get(differentiation), 0, y_pixel, kTextSpacingX, kTextSizeYUpdated);

		y_pixel += kTextSpacingY;

		char const* device_string = l10n::get(l10n::String::STRING_FOR_FOLLOW_DEVICE_UNASSIGNED);
		if (input().cable != nullptr) {
			device_string = input().cable->getDisplayName();
		}
		canvas.drawString(device_string, 0, y_pixel, kTextSpacingX, kTextSizeYUpdated);
		deluge::hid::display::OLED::setupSideScroller(0, device_string, kTextSpacingX, OLED_MAIN_WIDTH_PIXELS, y_pixel,
		                                              y_pixel + 8, kTextSpacingX, kTextSpacingY, false);

		y_pixel += kTextSpacingY;

		auto channel_label = l10n::String::STRING_FOR_CHANNEL;
		if (this->getValue() == MIDI_CHANNEL_MPE_LOWER_ZONE) {
			channel_label = l10n::String::STRING_FOR_MPE_LOWER_ZONE;
		}
		else if (this->getValue() == MIDI_CHANNEL_MPE_UPPER_ZONE) {
			channel_label = l10n::String::STRING_FOR_MPE_UPPER_ZONE;
		}
		else if (this->getValue() == MIDI_CHANNEL_NONE) {
			channel_label = l10n::String::STRING_FOR_FOLLOW_CHANNEL_UNASSIGNED;
		}
		else {
			std::array<char, 12> buffer{};
			intToString(this->getValue() + 1, buffer.data(), 1);
			canvas.drawString(buffer.data(), kTextSpacingX * 8, y_pixel, kTextSpacingX, kTextSizeYUpdated);
		}
		canvas.drawString(l10n::get(channel_label), 0, y_pixel, kTextSpacingX, kTextSizeYUpdated);
	}

	void drawValue() override {
		if (this->getValue() == MIDI_CHANNEL_MPE_LOWER_ZONE) {
			display->setText(l10n::get(l10n::String::STRING_FOR_MPE_LOWER_ZONE));
		}
		else if (this->getValue() == MIDI_CHANNEL_MPE_UPPER_ZONE) {
			display->setText(l10n::get(l10n::String::STRING_FOR_MPE_UPPER_ZONE));
		}
		else if (this->getValue() == MIDI_CHANNEL_NONE) {
			display->setText(l10n::get(l10n::String::STRING_FOR_NONE));
		}
		else {
			display->setTextAsNumber(static_cast<int16_t>(this->getValue() + 1));
		}
	}

	void selectEncoderAction(int32_t offset) override {
		if (this->getValue() == MIDI_CHANNEL_NONE) {
			if (offset > 0) {
				this->setValue(0);
			}
			else if (offset < 0) {
				this->setValue(MIDI_CHANNEL_MPE_UPPER_ZONE);
			}
		}
		else {
			this->setValue(this->getValue() + offset);
			if ((this->getValue() >= NUM_CHANNELS) || (this->getValue() < 0)) {
				this->setValue(MIDI_CHANNEL_NONE);
				input().clear();
				renderDisplay();
				return;
			}
		}
		// Integer would apply the encoder offset a second time. Commit the channel selected above.
		Number::selectEncoderAction(offset); // NOLINT(bugprone-parent-virtual-call)
	}

	void unlearnAction() override {
		this->setValue(MIDI_CHANNEL_NONE);
		input().clear();
		if (soundEditor.getCurrentMenuItem() == this) {
			renderDisplay();
		}
		else {
			display->displayPopup(l10n::get(l10n::String::STRING_FOR_UNLEARNED));
		}
	}

	bool learnNoteOn(MIDICable& cable, int32_t channel, int32_t /*noteCode*/) override {
		this->setValue(channel);
		input().cable = &cable;
		input().channelOrZone = channel;

		if (soundEditor.getCurrentMenuItem() == this) {
			renderDisplay();
		}
		else {
			display->displayPopup(l10n::get(l10n::String::STRING_FOR_LEARNED));
		}

		return true;
	}

	void learnCC(MIDICable& cable, int32_t channel, int32_t ccNumber, int32_t /*value*/) override {
		learnNoteOn(cable, channel, ccNumber);
	}

	void renderDisplay() {
		if (display->haveOLED()) {
			renderUIsForOled();
		}
		else {
			drawValue();
		}
	}

private:
	[[nodiscard]] virtual LearnedMIDI& input() const = 0;
};

} // namespace deluge::gui::menu_item::midi
