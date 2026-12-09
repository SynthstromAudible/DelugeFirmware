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

#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <tuple>

/// @file
/// @brief fp::Decimator: MI's 2× and 4× decimation, a helper over V that a kernel keeps in its State.
namespace deluge::dsp::fp {

/// @brief How a Decimator reduces R oversampled values to one.
enum class DecimatorMode : uint8_t {
	AVERAGE, ///< R = 2: their mean, MI's naive halving (phase distortion, wave terrain).
	FIR,     ///< R = 4: MI's 4× downsampler, a polyphase FIR across two output samples.
};

/// @brief R oversampled values in, one out: `accumulate(j, x)` for j = 0 … R − 1, then `read()` once per output
/// sample. A plain value over V (f32 or Pack<f32, N>) declaring its fields, so a kernel's State can hold one and Poly
/// packs it as it packs the State's own members; lane i of a pack is the scalar helper bit for bit.
/// @details Heavily based on Mutable Instruments' code, copyright 2016 Emilie Gillet (MIT License):
/// dsp/downsampler/4x_downsampler.h and its lut_4x_downsampler_fir. FIR: each value adds into this output by
/// coefficient 3 − j and into the next by coefficient j; `read` returns this output and moves the next one up.
/// AVERAGE: the values' sum times one half. Not a kernel: decimation is multi-rate, and the oversampling around it is
/// composition.
template <std::size_t R, DecimatorMode M, class V>
requires((M == DecimatorMode::FIR && R == 4) || (M == DecimatorMode::AVERAGE && R == 2))
struct Decimator {
	/// MI's lut_4x_downsampler_fir.
	static constexpr std::array<f32, 4> kFir{2.442415000e-02F, 9.297315000e-02F, 1.671293800e-01F, 2.154733200e-01F};

	V head{}; ///< The output being formed (FIR), or the running sum (AVERAGE).
	V tail{}; ///< The next output being formed (FIR only).
	// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
	static constexpr auto fields = std::tuple{&Decimator::head, &Decimator::tail};

	/// @brief Adds the oversampled value @p x, the @p j-th of the R that make one output.
	[[gnu::always_inline]] void accumulate(std::size_t j, V x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		assert(j < R);
		if constexpr (M == DecimatorMode::FIR) {
			head = head + (x * V{kFir[3 - j]});
			tail = tail + (x * V{kFir[j]});
		}
		else {
			head = head + (x * V{0.5F});
		}
	}

	/// @brief The output, after R accumulates; starts the next.
	[[nodiscard]] [[gnu::always_inline]] V read() {
		const V value = head;
		if constexpr (M == DecimatorMode::FIR) {
			head = tail;
			tail = V{0.F};
		}
		else {
			head = V{0.F};
		}
		return value;
	}
};

} // namespace deluge::dsp::fp
