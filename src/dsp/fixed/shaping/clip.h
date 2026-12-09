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

#include "dsp/core/fixed_point.h"
#include "dsp/core/kernel.h"
#include "dsp/core/mode.h"
#include "dsp/core/types.h"

#include <algorithm>
#include <cstdint>
#include <type_traits>

/// @file
/// @brief Clip: a hard clamp, one-sided or two-sided, as a processor kernel.
namespace deluge::dsp::fixed {

/// @brief Which side a Clip bounds.
enum class ClipMode : uint8_t {
	UNIPOLAR, ///< To [0, ceiling]: MI's hat VCA, which passes only the positive half.
	BIPOLAR,  ///< To [−ceiling, ceiling]: MI's CLIP on every drum's output.
};

/// @brief x held to [0, ceiling] or [−ceiling, ceiling], in Q<N>. Stateless.
/// @tparam N The format's fractional bits: 27 on the drums' resonator path, 31 on the FM drum.
template <int N>
struct Clip {
	using value_type = Q<N>; ///< A sample.
	using step_type = Q<N>;  ///< A sample: one step per sample.

	using Mode = ClipMode;                                         ///< The side bounded.
	using Modes = ModeList<ClipMode::UNIPOLAR, ClipMode::BIPOLAR>; ///< Both stateless.

	/// @brief What the owner sets.
	struct Settings {
		Q<N> ceiling = Q<N>::max();    ///< The bound; MI's full scale is 32767/32768.
		Mode mode = ClipMode::BIPOLAR; ///< The side bounded.
	};

	/// @brief What a step reads: the settings as set, the ceiling held non-negative.
	struct Coefficients {
		Q<N> ceiling = Q<N>::max();    ///< The bound, ≥ 0.
		Mode mode = ClipMode::BIPOLAR; ///< The side bounded.
	};

	/// @brief No state.
	struct State {};

	/// @brief The coefficients for @p s.
	[[nodiscard]] static constexpr Coefficients coefficients(const Settings& s) {
		return {.ceiling = std::max(s.ceiling, Q<N>{}), .mode = s.mode};
	}

	/// @brief One sample, clamped.
	template <Mode M>
	[[nodiscard]] [[gnu::always_inline]] static Q<N> step(const Coefficients& c, const EmptyBlock& /*b*/, State& /*s*/,
	                                                      Q<N> x) {
		if constexpr (M == ClipMode::UNIPOLAR) {
			return std::clamp(x, Q<N>{}, c.ceiling);
		}
		else {
			return std::clamp(x, neg_sat(c.ceiling), c.ceiling);
		}
	}
};

static_assert(processor_kernel<Clip<27>>);
static_assert(!std::is_polymorphic_v<Clip<27>>);

} // namespace deluge::dsp::fixed
