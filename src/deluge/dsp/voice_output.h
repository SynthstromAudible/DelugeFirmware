/*
 * Copyright © 2026 Mark Adams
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

#include "util/fixedpoint.h"
#include <argon.hpp>
#include <cstddef>
#include <cstdint>
#include <span>

namespace deluge::dsp {

/// Adds a mono voice to its sound, at a level (Q31) that's stepped by the increment before each sample
[[gnu::noinline]] inline void addVoice(const q31_t* in, std::span<q31_t> out, q31_t levelFrom, q31_t levelIncrement) {
	constexpr size_t kLanes = Argon<int32_t>::lanes;
	const size_t frames = out.size();
	const auto increment = static_cast<uint32_t>(levelIncrement);
	auto level = static_cast<uint32_t>(levelFrom) + increment; // Unsigned, so that wrapping is defined
	Argon<uint32_t> levels{level, level + increment, level + 2 * increment, level + 3 * increment};
	const Argon<uint32_t> step{4 * increment};

	size_t i = 0;
	for (; i + kLanes <= frames; i += kLanes) {
		const auto voice = Argon<int32_t>::Load(in + i).MultiplyRoundFixedQMax(levels.template As<int32_t>());
		(Argon<int32_t>::Load(&out[i]) + voice).StoreTo(&out[i]);
		levels = levels + step;
	}

	level += static_cast<uint32_t>(i) * increment;
	for (; i < frames; i++) {
		out[i] += multiply_32x32_rshift32_rounded(in[i], static_cast<q31_t>(level)) << 1;
		level += increment;
	}
}

} // namespace deluge::dsp
