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
#include "gui/menu_item/selection.h"
#include "io/midi/midi_engine.h"

namespace deluge::gui::menu_item::midi {
/// MIDI > Latch > Mode: what a synth's sustain, from its pedal or the triplets button's latch, does to the notes
/// recorded while it holds them on (MIDILatchMode)
class LatchMode final : public Selection {
public:
	using Selection::Selection;
	void readCurrentValue() override { this->setValue(midiEngine.midiLatchMode); }
	void writeCurrentValue() override { midiEngine.midiLatchMode = this->getValue<MIDILatchMode>(); }
	deluge::vector<std::string_view> getOptions(OptType optType) override {
		using enum l10n::String;
		const bool full = optType == OptType::FULL;
		return {
		    l10n::getView(full ? STRING_FOR_LATCH_RECORD_AUTOMATION : STRING_FOR_LATCH_RECORD_AUTOMATION_SHORT),
		    l10n::getView(full ? STRING_FOR_LATCH_HOLD_NOTE_OFF : STRING_FOR_LATCH_HOLD_NOTE_OFF_SHORT),
		};
	}
};
} // namespace deluge::gui::menu_item::midi
