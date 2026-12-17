/*
 * Copyright (c) 2026 Alexander Lane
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

#include "gui/menu_item/submenu.h"
#include "gui/menu_item/toggle.h"
#include "model/instrument/midi_instrument.h"
#include "model/output.h"
#include "model/song/song.h"
#include "util/cfunctions.h"
#include <array>

namespace deluge::gui::menu_item::midi {

class AdditionalChannelsSubmenu : public Submenu {
public:
	using Submenu::Submenu;

	// Only MIDI tracks on a regular channel (not an MPE zone or internal destination) have additional channels
	bool isRelevant(ModControllableAudio* modControllable, int32_t whichThing) const override {
		Output* output = getCurrentOutput();
		return (output && output->type == OutputType::MIDI_OUT && !((MIDIInstrument*)output)->sendsToMPE()
		        && !((MIDIInstrument*)output)->sendsToInternal());
	}
};

// Ticks or unticks one additional channel. The track's own channel always shows ticked and can't be unticked
class AdditionalChannelToggle : public Toggle {
public:
	AdditionalChannelToggle(l10n::String newName, uint8_t newChannel) : Toggle(newName, newName), channel{newChannel} {}

	void readCurrentValue() override {
		MIDIInstrument* midiInstrument = (MIDIInstrument*)getCurrentOutput();
		this->setValue(channel == midiInstrument->getChannel()
		               || (midiInstrument->additionalChannels & (1 << channel)));
	}
	void writeCurrentValue() override {
		MIDIInstrument* midiInstrument = (MIDIInstrument*)getCurrentOutput();
		if (channel == midiInstrument->getChannel()) {
			return;
		}
		if (this->getValue()) {
			midiInstrument->setAdditionalChannels(midiInstrument->additionalChannels | (1 << channel));
		}
		else {
			midiInstrument->setAdditionalChannels(midiInstrument->additionalChannels & ~(1 << channel));
		}
	}

	// The channel number, with the letter another track would get on it (e.g. "8A" if a track is already on 8), so
	// it reads like the track channels do. Display only
	[[nodiscard]] std::string_view getName() const override {
		MIDIInstrument* midiInstrument = (MIDIInstrument*)getCurrentOutput();
		int32_t suffix = (channel == midiInstrument->getChannel()) ? midiInstrument->channelSuffix
		                                                           : currentSong->getMaxMIDIChannelSuffix(channel);
		slotToString(channel + 1, suffix, label.data(), 1);
		return label.data();
	}

private:
	uint8_t channel;
	mutable std::array<char, 12> label{};
};

// Ticks every channel, or if they're all ticked already, unticks all but the track's own
class AdditionalChannelsAllToggle : public Toggle {
public:
	using Toggle::Toggle;

	void readCurrentValue() override {
		MIDIInstrument* midiInstrument = (MIDIInstrument*)getCurrentOutput();
		this->setValue((midiInstrument->additionalChannels | (1 << midiInstrument->getChannel())) == 0xFFFF);
	}
	void writeCurrentValue() override {
		MIDIInstrument* midiInstrument = (MIDIInstrument*)getCurrentOutput();
		midiInstrument->setAdditionalChannels(this->getValue() ? (0xFFFF & ~(1 << midiInstrument->getChannel())) : 0);
	}
};

} // namespace deluge::gui::menu_item::midi
