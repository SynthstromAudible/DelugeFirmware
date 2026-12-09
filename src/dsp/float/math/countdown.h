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

#include "dsp/core/pack_f32.h"
#include "dsp/core/sample.h"

#include <concepts>
#include <cstdint>

/// @file
/// @brief Countdown: a trigger that fires at an exact sample of a later block, branch-free over V.
/// @details A kernel keeps one countdown per trigger as a V field of its State. An event (run between blocks, on one
/// lane through `Poly::on` or on a Mono) arms it with the trigger's offset into the next block; an offset past that
/// block carries over, since the count runs on across blocks. Each sample the step asks @ref Countdown::fires, which
/// holds on the sample the count reaches 0 and counts down after; an idle countdown holds −1 and stays there. The
/// values are integers held in floats, exact up to 2^24 samples, the longest offset @ref Countdown::arm takes.
namespace deluge::dsp::fp {

/// An idle countdown: it never fires.
inline constexpr f32 kCountdownIdle = -1.F;

/// @brief A trigger's countdown over V, and the functions on one.
template <class V>
struct Countdown {
	V remaining{kCountdownIdle}; ///< Samples until it fires, or kCountdownIdle.

	/// The longest offset: past 2^24 the count is no longer exact in a float (2^25 − 1 rounds back to 2^25 and the
	/// countdown would never fire), so a later offset is held here.
	static constexpr uint32_t kLongest = uint32_t{1} << 24U;

	/// @brief Arm a scalar countdown to fire @p offset samples into the next block (held to 2^24). A countdown holds
	/// one trigger: of a pending one and this, the earlier is kept, so the first of two triggers in a block lands on
	/// its sample.
	static void arm(f32& remaining, uint32_t offset) {
		const auto at = static_cast<f32>(offset < kLongest ? offset : kLongest);
		remaining = remaining >= 0.F && remaining < at ? remaining : at;
	}

	/// @brief Whether it fires on this sample (a bool on a scalar, a mask on a pack); then counts down, an idle one
	/// staying idle.
	[[nodiscard]] [[gnu::always_inline]] static auto fires(V& remaining) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const V zero{0.F};
		const auto pending = remaining >= zero;
		const auto at_zero = remaining <= zero;
		remaining = select(pending, remaining - V{1.F}, remaining);
		if constexpr (std::same_as<V, f32>) {
			return pending && at_zero;
		}
		else {
			return pending & at_zero;
		}
	}
};

} // namespace deluge::dsp::fp
