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
#include "integer.h"
#include "processing/sound/sound.h"
#include "processing/sound/synth_mode_traits.h"

namespace deluge::gui::menu_item::patched_param {

/// An Integer menu item for one of SynthMode::KEOS's params (src/dsp/keos): relevant only in KEOS mode, and drawn
/// with the value bar like the other patched-param items. Mirrors IntegerNonFM's mode gating — the value/display flow
/// is the plain Integer one, so the param's 0..2^30 final value is shown as the 0..50 menu position it maps from.
class IntegerKeos : public Integer {
public:
	using Integer::Integer;

	bool isRelevant(ModControllableAudio* modControllable, int32_t whichThing) const override {
		Sound* sound = static_cast<Sound*>(modControllable);
		return synth_mode::usesKeosModels(sound->synthMode);
	}

	[[nodiscard]] RenderingStyle getRenderingStyle() const override { return BAR; }
};

} // namespace deluge::gui::menu_item::patched_param