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
#include "gui/menu_item/formatted_title.h"
#include "gui/menu_item/paired_sound.h"
#include "gui/menu_item/source/patched_param.h"
#include "processing/sound/sound.h"
#include "processing/sound/synth_mode_traits.h"

namespace deluge::gui::menu_item::osc::source {
/// In SynthMode::VIRTUAL_ANALOG this is the oscillator's shape: the saw's bend, the sine's own feedback. The square
/// doesn't use it. In SynthMode::PHYSICAL it's the exciter's position: where it strikes or plucks its resonator
class Feedback final : public menu_item::source::PatchedParam, public FormattedTitle {
public:
	Feedback(l10n::String name, l10n::String title_format_str, int32_t newP, uint8_t source_id)
	    : PatchedParam(name, newP, source_id), FormattedTitle(title_format_str, source_id + 1),
	      analog_title_(l10n::String::STRING_FOR_OSC_SHAPE_MENU_TITLE, source_id + 1),
	      physical_title_(l10n::String::STRING_FOR_OSC_POSITION_MENU_TITLE, source_id + 1) {}

	[[nodiscard]] std::string_view getName() const override {
		if (editingPhysicalSound()) {
			return l10n::getView(l10n::String::STRING_FOR_POSITION);
		}
		return editingPairedSound() ? l10n::getView(l10n::String::STRING_FOR_SHAPE) : PatchedParam::getName();
	}
	[[nodiscard]] std::string_view getTitle() const override {
		if (editingPhysicalSound()) {
			return physical_title_.title();
		}
		return editingPairedSound() ? analog_title_.title() : FormattedTitle::title();
	}
	[[nodiscard]] RenderingStyle getRenderingStyle() const override { return BAR; }

	bool isRelevant(ModControllableAudio* modControllable, int32_t whichThing) const override {
		Sound* sound = static_cast<Sound*>(modControllable);
		if (synth_mode::usesKeosModels(sound->synthMode)) {
			return false; // Keos has no FM pair (osc 2 was cut for CPU)
		}
		if (synth_mode::usesPhysicalModels(sound->synthMode)) {
			// Every exciter's position (voice_physical.cpp), but in Chain only the one that strikes a resonator: the
			// first's while resonator 1 is on, as it feeds resonator 2 from itself alone, and the second's while it's
			// OFF, as resonator 2 is then struck at the second's position. A resonator is OFF for any type its
			// controls don't apply to, as the voice takes it (resonatorFor())
			if (sound->physicalRouting != PhysicalRouting::CHAIN) {
				return true;
			}
			const bool firstOn =
			    modulatorControlApplies(sound->synthMode, sound->analogWarpTypes[0], WarperControl::LEVEL);
			return (source_id_ == 0) == firstOn;
		}
		if (synth_mode::usesAnalogOscillators(sound->synthMode)) {
			// The saw's shape and the sine's feedback; the square doesn't use it (voice_virtual_analog.cpp)
			const OscType type = sound->sources[source_id_].oscType;
			return type != OscType::SQUARE && type != OscType::ANALOG_SQUARE;
		}
		return synth_mode::hasCarrierFeedback(sound->synthMode) || sound->sources[source_id_].oscType == OscType::DX7;
	}

private:
	FormattedTitle analog_title_;
	FormattedTitle physical_title_;
};

} // namespace deluge::gui::menu_item::osc::source
