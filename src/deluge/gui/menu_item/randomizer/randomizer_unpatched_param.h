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
#include "gui/menu_item/sequencer_param.h"
#include "gui/ui/sound_editor.h"

#include <util/comparison.h>

namespace deluge::gui::menu_item::randomizer {
class RandomizerUnpatchedParam : public SequencerParam {
public:
	using SequencerParam::SequencerParam;

	RandomizerUnpatchedParam(l10n::String newName, l10n::String title, int32_t newP, RenderingStyle style)
	    : SequencerParam(newName, title, newP), style_(style) {}

	bool isRelevant(ModControllableAudio* modControllable, int32_t whichThing) const override {
		if (soundEditor.editingCVOrMIDIClip() || soundEditor.editingNonAudioDrumRow()) {
			return false;
		}

		using namespace modulation::params;
		const auto p = static_cast<Sequencer>(getP());
		const bool isGlobal =
		    util::one_of(p, {SEQUENCER_SPREAD_VELOCITY, SEQUENCER_NOTE_PROBABILITY, SEQUENCER_REVERSE_PROBABILITY});

		return isGlobal || soundEditor.currentArpSettings->mode != ArpMode::OFF;
	}

	void getColumnLabel(StringBuf& label) override {
		label.append(deluge::l10n::get(deluge::l10n::built_in::seven_segment, this->name));
	}

	[[nodiscard]] RenderingStyle getRenderingStyle() const override { return style_; }

private:
	RenderingStyle style_ = KNOB;
};

class RandomizerSoundOnlyUnpatchedParam final : public SequencerParam {
public:
	using SequencerParam::SequencerParam;
	bool isRelevant(ModControllableAudio* modControllable, int32_t whichThing) const override {
		return !soundEditor.editingCVOrMIDIClip() && !soundEditor.editingKitAffectEntire()
		       && !soundEditor.editingNonAudioDrumRow() && soundEditor.currentArpSettings->mode != ArpMode::OFF;
	}
	void getColumnLabel(StringBuf& label) override {
		label.append(deluge::l10n::getView(deluge::l10n::built_in::seven_segment, this->name).data());
	}
};

class RandomizerNonKitSoundUnpatchedParam final : public SequencerParam {
public:
	using SequencerParam::SequencerParam;

	RandomizerNonKitSoundUnpatchedParam(l10n::String newName, l10n::String title, int32_t newP, RenderingStyle style)
	    : SequencerParam(newName, title, newP), style_(style) {}

	bool isRelevant(ModControllableAudio* modControllable, int32_t whichThing) const override {
		return !soundEditor.editingCVOrMIDIClip() && !soundEditor.editingKit()
		       && soundEditor.currentArpSettings->mode != ArpMode::OFF;
	}
	void getColumnLabel(StringBuf& label) override {
		label.append(deluge::l10n::get(deluge::l10n::built_in::seven_segment, this->name));
	}
	[[nodiscard]] RenderingStyle getRenderingStyle() const override { return style_; }

private:
	RenderingStyle style_ = KNOB;
};

} // namespace deluge::gui::menu_item::randomizer
