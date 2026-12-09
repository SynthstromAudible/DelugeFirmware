/*
 * Copyright (c) 2014-2023 Synthstrom Audible Limited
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
#include "gui/l10n/l10n.h"
#include "gui/menu_item/midi/input_channel.h"
#include "gui/menu_item/selection.h"
#include "io/midi/midi_engine.h"
#include "io/midi/midi_transpose.h"

namespace deluge::gui::menu_item::midi {
class TransposeChannel final : public InputChannel {
public:
	using InputChannel::InputChannel;

private:
	[[nodiscard]] LearnedMIDI& input() const override {
		return midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::TRANSPOSE)];
	}
};

class Transpose final : public Selection {
public:
	using Selection::Selection;
	void readCurrentValue() override { this->setValue(MIDITranspose::controlMethod); }
	void writeCurrentValue() override { MIDITranspose::controlMethod = this->getValue<MIDITransposeControlMethod>(); }
	deluge::vector<std::string_view> getOptions(OptType optType) override {
		(void)optType;
		using enum l10n::String;
		return {
		    l10n::getView(STRING_FOR_TRANSPOSE_INKEY),
		    l10n::getView(STRING_FOR_TRANSPOSE_CHROMATIC),
		};
	}
};
} // namespace deluge::gui::menu_item::midi
