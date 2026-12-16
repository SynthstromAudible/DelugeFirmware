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
 *
 * Heavily based on Mutable Instruments' code, copyright 2013 Emilie Gillet (MIT License):
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
 * documentation files (the "Software"), to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to
 * permit persons to whom the Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all copies or substantial portions of
 * the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO
 * THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,
 * TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

#pragma once

#include "dsp/core/fixed_point.h"
#include "dsp/core/kernel.h"
#include "dsp/core/sample.h"
#include "dsp/core/types.h"
#include "dsp/fixed/tables/expo_decay_curve.h"

#include <cmath>
#include <cstdint>
#include <type_traits>

/// @file
/// @brief ExpoDecay: a one-shot exponential decay from 1 to 0 in a set time, as a generator kernel.
namespace deluge::dsp::fixed {

/// @brief MI's FM drum envelope: a phase that runs from 0 to its end in the set time and holds there, read through
/// @ref tables::kExpoDecayCurve, so the output falls from 1 to 0 along 1 − (1 − e^(−4x))/(1 − e^(−4·255/256)). Q31,
/// 0 to just under 1.
/// @details Each step advances the phase by its increment, holding at the end once a step would pass it (MI's
/// overflow check), then reads the curve with Interpolate824's linear interpolation: entry phase ≫ 24, fraction
/// (phase ≫ 8) & 0xFFFF. A trigger at offset k restarts the phase on sample k, so that sample already reads one
/// increment in, as MI's does. State{} is idle, at the end, and silent.
struct ExpoDecay {
	using value_type = Q<31>; ///< The level, 0 to just under 1.
	using step_type = Q<31>;  ///< A level: one step per sample.

	/// @brief What the owner sets.
	struct Settings {
		f32 time_s = 0.1F;         ///< From the trigger to 0, in seconds.
		f32 sample_rate = 44100.F; ///< In Hz.
	};

	/// @brief What a step reads.
	struct Coefficients {
		uint32_t increment = 1; ///< ⌊2³² / (time · fs)⌋, at least 1.
	};

	/// @brief The phase. State{} is idle: at the end, silent.
	struct State {
		uint32_t phase = 0xFFFF'FFFFU; ///< The decay's progress, a whole decay per 2³².
		uint32_t arm_in = 0;           ///< Samples until the earlier waiting trigger restarts the phase; 0 for none.
		uint32_t arm2_in = 0;          ///< The same for a later one in the same block; 0 for none.
	};

	/// @brief The coefficients for @p s, in double so a time from one of MI's increments gives it back.
	[[nodiscard]] static Coefficients coefficients(const Settings& s) {
		const double samples = static_cast<double>(s.time_s) * static_cast<double>(s.sample_rate);
		const double increment = samples > 0.0 ? std::floor(4294967296.0 / samples) : 4294967295.0;
		return {.increment = static_cast<uint32_t>(std::fmin(std::fmax(increment, 1.0), 4294967295.0))};
	}

	/// @brief Restart the decay on sample @p offset of the next block.
	/// @details Two triggers may wait at once, so a flam inside one block restarts twice; a third replaces the later.
	static void trigger_at(State& s, uint32_t offset) {
		const uint32_t in = offset + 1U;
		if (s.arm_in == 0 || s.arm_in == in) {
			s.arm_in = in;
		}
		else if (in < s.arm_in) {
			s.arm2_in = s.arm_in;
			s.arm_in = in;
		}
		else {
			s.arm2_in = in;
		}
	}

	/// @brief One sample of the level.
	[[nodiscard]] [[gnu::always_inline]] static Q<31> step(const Coefficients& c, const EmptyBlock& /*b*/, State& s) {
		if (s.arm_in > 0) {
			--s.arm_in;
			s.arm2_in -= s.arm2_in > 0 ? 1U : 0U;
			if (s.arm_in == 0) {
				s.phase = 0;
				s.arm_in = s.arm2_in;
				s.arm2_in = 0;
			}
		}
		const uint32_t next = s.phase + c.increment;
		s.phase = next < c.increment ? 0xFFFF'FFFFU : next;
		const uint32_t index = s.phase >> 24U;
		const uint32_t a = tables::kExpoDecayCurve[index];
		const uint32_t b = tables::kExpoDecayCurve[index + 1U];
		const uint32_t fraction = (s.phase >> 8U) & 0xFFFFU;
		const uint32_t level = a - (((a - b) * fraction) >> 16U);
		// Boundary: the curve is UQ16 table data; its level, below 2^16, is the Q31 level shifted up 15.
		return Q<31>::from_raw(static_cast<int32_t>(level << 15U));
	}
};

static_assert(generator_kernel<ExpoDecay>);
static_assert(!std::is_polymorphic_v<ExpoDecay>);

} // namespace deluge::dsp::fixed
