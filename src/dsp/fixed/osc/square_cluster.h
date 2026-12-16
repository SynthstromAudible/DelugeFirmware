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

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <type_traits>

/// @file
/// @brief SquareCluster: N naive squares summed, the 808 hat's metal, as a generator kernel.
namespace deluge::dsp::fixed {

/// @brief N square waves, each the top bit of its own phase accumulator, summed and scaled: the output is the level
/// times how many squares are high, from 0 to N × level. Unipolar; the owner's filter removes the DC.
/// @details Naive by design: the squares alias, and on MI's hat the aliasing is part of the fizz. Their partials
/// fold to different places at 44.1 kHz than at 48 kHz, so the metal differs a little between the two rates.
/// @tparam N The number of squares.
template <std::size_t N>
struct SquareCluster {
	static_assert(N > 0);

	using value_type = Q<27>; ///< A sample, 0 to N × level.
	using step_type = Q<27>;  ///< A sample: one step per sample.

	/// @brief What the owner sets.
	struct Settings {
		std::array<f32, N> hz{};   ///< Each square's frequency, in Hz.
		Q<27> level{};             ///< What one high square adds.
		f32 sample_rate = 44100.F; ///< In Hz.
	};

	/// @brief What a step reads.
	struct Coefficients {
		std::array<uint32_t, N> increment{}; ///< ⌊hz · 2³² / fs⌋ per square.
		Q<27> level{};                       ///< As set.
	};

	/// @brief The phases. State{} starts every square at 0, as MI's hat does.
	struct State {
		std::array<uint32_t, N> phase{}; ///< Each square's phase, a full turn per 2³².
	};

	/// @brief The coefficients for @p s. The increments truncate, as MI's C casts do, computed in double so a
	/// whole-Hz frequency gives MI's increment exactly.
	[[nodiscard]] static Coefficients coefficients(const Settings& s) {
		Coefficients c{.level = s.level};
		const auto fs = static_cast<double>(s.sample_rate);
		for (std::size_t k = 0; k < N; ++k) {
			const double turns = std::fmax(0.0, static_cast<double>(s.hz[k]) / fs);
			c.increment[k] = static_cast<uint32_t>(std::fmin(std::floor(turns * 4294967296.0), 4294967295.0));
		}
		return c;
	}

	/// @brief One sample: advance every phase, then the level times the number of squares high.
	[[nodiscard]] [[gnu::always_inline]] static Q<27> step(const Coefficients& c, const EmptyBlock& /*b*/, State& s) {
		Q<27> y{};
		for (std::size_t k = 0; k < N; ++k) {
			s.phase[k] += c.increment[k];
			y = (s.phase[k] >> 31U) != 0U ? add_sat(y, c.level) : y;
		}
		return y;
	}
};

static_assert(generator_kernel<SquareCluster<6>>);
static_assert(!std::is_polymorphic_v<SquareCluster<6>>);

} // namespace deluge::dsp::fixed
