/*
 * Copyright © 2026 Synthstrom Audible Limited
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
#include "gui/menu_item/value_scaling.h"
#include "model/voice/paired_source_controls.h"
#include "processing/sound/sound.h"

namespace deluge::gui::menu_item::modulator {

/// A modulator's pulse width, in the virtual analog mode its warper's own timbre ("Timbre"), as an oscillator's pulse
/// width is its timbre there. Bipolar like a pan, 0 in the middle. In the physical mode it's its resonator's damping,
/// from 0 at the bottom, where the resonator is undamped, to 50: a bar, over the same stored range. Shown only while
/// the modulator's warp reads it (warpUses())
class PulseWidth final : public source::PatchedParam, public FormattedTitle {
public:
	PulseWidth(l10n::String name, l10n::String title_format_str, int32_t newP, uint8_t source_id)
	    : PatchedParam(name, newP, source_id), FormattedTitle(title_format_str, source_id + 1),
	      damping_title_(l10n::String::STRING_FOR_MOD_DAMPING_MENU_TITLE, source_id + 1) {}

	[[nodiscard]] std::string_view getName() const override {
		return editingPhysicalSound() ? l10n::getView(l10n::String::STRING_FOR_DAMPING) : PatchedParam::getName();
	}
	[[nodiscard]] std::string_view getTitle() const override {
		return editingPhysicalSound() ? damping_title_.title() : FormattedTitle::title();
	}

	int32_t getFinalValue() override { return computeFinalValueForPan(this->getValue() - displayOffset()); }
	void readCurrentValue() override { this->setValue(computeCurrentValueForPan(getControlValue()) + displayOffset()); }

	[[nodiscard]] int32_t getMinValue() const override { return editingPhysicalSound() ? 0 : kMinMenuRelativeValue; }
	[[nodiscard]] int32_t getMaxValue() const override {
		return editingPhysicalSound() ? kMaxMenuRelativeValue * 2 : kMaxMenuRelativeValue;
	}
	[[nodiscard]] RenderingStyle getRenderingStyle() const override { return editingPhysicalSound() ? BAR : PAN; }

	bool isRelevant(ModControllableAudio* modControllable, int32_t whichThing) const override {
		Sound* sound = static_cast<Sound*>(modControllable);
		return modulatorControlApplies(sound->synthMode, sound->analogWarpTypes[source_id_], WarperControl::TIMBRE);
	}

private:
	/// What the shown value is above the stored pan-style one: the damping starts at the bottom of the range
	[[nodiscard]] static int32_t displayOffset() { return editingPhysicalSound() ? kMaxMenuRelativeValue : 0; }

	FormattedTitle damping_title_;
};

} // namespace deluge::gui::menu_item::modulator
