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
<<<<<<< HEAD
=======
#include "gui/menu_item/toggle.h"
#include "gui/views/view.h"
#include "io/midi/midi_engine.h"
>>>>>>> 85c561e887 (Fix/transpose menu (#5507))
#include "io/midi/midi_transpose.h"
#include "model/instrument/non_audio_instrument.h"
#include "model/model_stack.h"
#include "model/song/song.h"

namespace deluge::gui::menu_item::midi {
<<<<<<< HEAD
=======
class TransposeChannel final : public InputChannel {
public:
	using InputChannel::InputChannel;

private:
	[[nodiscard]] LearnedMIDI& input() const override {
		return midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::TRANSPOSE)];
	}
};

/// Actions > Transpose in a MIDI clip's menu: whether the clip's notes transpose the song instead of going out on a
/// MIDI channel. The only way to route a clip to transpose (#5356); SELECT never does.
class RouteToTranspose final : public Toggle {
public:
	using Toggle::Toggle;
	void readCurrentValue() override {
		Output* output = getCurrentOutput();
		this->setValue(output->type == OutputType::MIDI_OUT
		               && static_cast<NonAudioInstrument*>(output)->getChannel() == MIDI_CHANNEL_TRANSPOSE);
	}
	void writeCurrentValue() override {
		char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);
		view.setClipRoutedToTranspose(modelStack, this->getValue());
		readCurrentValue(); // Shows where the clip ended up, if the change wasn't allowed
	}
	bool isRelevant(ModControllableAudio* /*modControllable*/, int32_t /*whichThing*/) const override {
		return getCurrentOutput()->type == OutputType::MIDI_OUT;
	}
};

>>>>>>> 85c561e887 (Fix/transpose menu (#5507))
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
