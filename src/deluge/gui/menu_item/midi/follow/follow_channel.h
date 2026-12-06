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
#include "gui/menu_item/formatted_title.h"
#include "gui/menu_item/midi/input_channel.h"
#include "io/midi/midi_engine.h"

namespace deluge::gui::menu_item::midi {
class FollowChannel : public InputChannel {
public:
	FollowChannel(l10n::String name, l10n::String title, MIDIFollowChannelType type)
	    : InputChannel(name, title), type_(type) {}

private:
	[[nodiscard]] LearnedMIDI& input() const override {
		return midiEngine.midiFollowChannelType[util::to_underlying(type_)];
	}
	MIDIFollowChannelType type_;
};

class FollowChannelTrack : public FollowChannel, FormattedTitle {
public:
	FollowChannelTrack(l10n::String newName, l10n::String title, MIDIFollowChannelType type, int32_t trackIndex)
	    : FollowChannel(newName, title, type), FormattedTitle(newName, trackIndex) {}

	[[nodiscard]] std::string_view getName() const override { return FormattedTitle::title(); }
	[[nodiscard]] std::string_view getTitle() const override { return FormattedTitle::title(); }
};

} // namespace deluge::gui::menu_item::midi
