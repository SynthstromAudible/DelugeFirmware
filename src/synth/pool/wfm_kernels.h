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
#include "dsp/float/osc/band_read.h"
#include "dsp/float/osc/saw_bands.h"
#include "dsp/float/osc/u32_pack.h"

#include <bit>
#include <concepts>
#include <cstdint>
#include <numbers>

/// @file
/// @brief The Wavetable FM operator arithmetic, one definition the stage and the specs' scalar reference both call, so
/// the two agree bit for bit. An operator's level signal is s = read · envelope; it sends s · mod and is heard as
/// s · output; a send to operator i reads its source's current s when the source is lower, its previous one when it is
/// higher, and the average of its last two when it is i itself.
namespace deluge::synth::fp::wfm {

using dsp::f32;

/// @brief A phase offset of @p cycles cycles as a u32 phase step (wrapping): cycles in 1/2^24 steps, at most ±127
/// cycles, NaN as 0.
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline dsp::fp::U32Of<V> phase_offset(V cycles) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const V scaled = dsp::clamp_lanes(dsp::or_if_nan(cycles, 0.f), -127.f, 127.f) * V{16777216.f};
	if constexpr (std::same_as<V, f32>) {
		return static_cast<uint32_t>(static_cast<int32_t>(scaled)) << 8U;
	}
	else {
		constexpr std::size_t kN = dsp::fp::kLanesOf<V>;
		const auto ints = __builtin_convertvector(scaled.v, dsp::detail::I32Lanes<kN>);
		return dsp::fp::U32Pack<kN>{std::bit_cast<dsp::detail::U32Lanes<kN>>(ints)} << 8;
	}
}

/// @brief A phase depth's modulation index: cycles of phase offset per unit of send, @p d² · 2.
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline V phase_depth(V d) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	return (d * d) * V{2.f};
}

/// @brief A self send's level signal: the average of its last two, @p last and @p before.
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline V self_level(V last, V before) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	return (last + before) * V{0.5f};
}

/// @brief A frame position clamped to [0, 1], NaN as 0.
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline V clamp_position(V y) {
	return dsp::clamp_lanes(dsp::or_if_nan(y, 0.f), 0.f, 1.f);
}

/// @brief A SINE operator's read: the saw set's last band (−(2/π)·sin), rescaled to a sine of peak 1, at @p phase.
/// @pre build_saw_bands() has run.
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline V sine_read(dsp::fp::U32Of<V> phase) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	using P = dsp::fp::U32Of<V>;
	constexpr std::size_t kBand = dsp::fp::kSawBands - 1;
	// Constants, folded here: band_offset is a loop, called each sample if left to run
	constexpr auto kStart = static_cast<uint32_t>(dsp::fp::band_offset(kBand));
	constexpr uint32_t kBits = dsp::fp::band_bits(kBand);
	return dsp::fp::read_band<V>(dsp::fp::saw_bands(), P{kStart}, P{kBits}, phase) * V{-std::numbers::pi_v<f32> / 2.f};
}

/// @brief An envelope's level @p i render samples into a block that glides from @p start by @p step a sample.
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline V env_at(V start, V step, f32 i) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	return start + (step * V{i});
}

} // namespace deluge::synth::fp::wfm
