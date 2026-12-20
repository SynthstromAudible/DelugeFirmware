/*
 * Copyright © 2014-2026 Synthstrom Audible Limited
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

#include "synth/matrix/param_functions.h"
#include "dsp/core/fixed_point_names.h"
#include "dsp/fixed/curves/param_curve.h"
#include "modulation/params/param.h"
import std.compat;

namespace params = deluge::modulation::params;
namespace curves = deluge::dsp::fixed;

int32_t final_parameter_value_exp_with_dumb_envelope_hack(deluge::dsp::Q<31> neutral, deluge::dsp::Q<29> combination,
                                                          int32_t p) {
	if (params::LOCAL_ENV_0_DECAY <= p && p <= params::LOCAL_ENV_3_RELEASE) {
		// The neutral times the release rate: the high word, in the neutral's units
		return mul(neutral, curves::release_rate(combination)).raw();
	}
	if (params::LOCAL_ENV_0_ATTACK <= p && p <= params::LOCAL_ENV_3_ATTACK) {
		// An attack is the exponential of the negated combination; saturating, so the most negative patching is the
		// fastest attack
		combination = neg_sat(combination);
	}
	return curves::curve_exponential(neutral, combination).raw();
}
