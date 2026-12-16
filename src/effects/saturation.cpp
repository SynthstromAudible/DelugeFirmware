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

#include "effects/saturation.h"
#include "dsp/core/fixed_point.h"
#include "dsp/core/stereo_sample.h"
#include <cstdint>
#include <span>

namespace deluge::effects {

void Saturation::process(std::span<dsp::StereoSample> block, const SaturationParams& params) {
	const uint32_t amount = params.clipping_amount;
	if (params.variant == SaturationVariant::Chain && amount == 0) {
		return;
	}
	const bool voice = params.variant == SaturationVariant::Voice;
	const Curve::Coefficients c = Curve::coefficients({.drive = drive(voice, amount)});
	const uint32_t up = shift(voice, amount);
	for (dsp::StereoSample& sample : block) {
		// The make-up gain: a shift by the amount's octaves, wrapping
		sample.l = scale_shl_wrap(Curve::step(c, {}, left_, sample.l), static_cast<int>(up));
		sample.r = scale_shl_wrap(Curve::step(c, {}, right_, sample.r), static_cast<int>(up));
	}
}

} // namespace deluge::effects
