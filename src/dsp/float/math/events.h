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

/// @file
/// @brief Per-lane conditions and event times for kernels whose events (a wrap, an edge, a reset) are evaluated with
/// masks instead of branches, so the lanes of a pack stay in lockstep.
namespace deluge::dsp::fp::detail {

/// @brief Both of two per-lane conditions: && on a scalar's bools, & on a pack's masks.
template <class M>
[[nodiscard]] [[gnu::always_inline]] inline M both(M a, M b) {
	if constexpr (std::same_as<M, bool>) {
		return a && b;
	}
	else {
		return a & b;
	}
}

/// @brief Either of two per-lane conditions: || on a scalar's bools, | on a pack's masks.
template <class M>
[[nodiscard]] [[gnu::always_inline]] inline M either(M a, M b) {
	if constexpr (std::same_as<M, bool>) {
		return a || b;
	}
	else {
		return a | b;
	}
}

/// @brief @p t clamped to [0, 1], NaN taking 0: an event's time within its sample, safe whatever the ramps did.
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline V event_time(V t) {
	return min(select(t > V{0.F}, t, V{0.F}), V{1.F});
}

} // namespace deluge::dsp::fp::detail
