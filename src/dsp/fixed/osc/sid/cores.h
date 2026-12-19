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

#include "dsp/fixed/osc/analog/core.h"
#include "dsp/fixed/osc/sid/waves.h"
#include <cstdint>

/// @file
/// @brief The SID's plain waves as oscillator cores (analog/core.h), so the complex engine's driver renders them: its
/// NEON pass 8 samples at a time, and its band limiting, which finds each jump with integer steps rather than testing
/// every sample.
///
/// Each reads the chip's 12 bits at its phase (waves.h), less its mean over a cycle (its DC, which the oscillator takes
/// off), in the 12 bits' half range: a saw goes ±1. The params they take, as BlockParams (the same all block):
///  - timbre: the 12-bit pulse width register (the pulse)
///  - colour: the wave's mean, in the 12 bits' units (wave_mean())
/// (BlockParams is the driver's, made for the complex engine's controls; the SID's oscillators make their own, so
/// these say what each means here)
namespace deluge::dsp::fixed::sid {

namespace analog = deluge::dsp::fixed::analog;

/// The 12 bits' half range, in which a core's wave goes ±1 (a saw's)
inline constexpr float kPerStep = 1.f / 2048.f;

/// The params a core takes for a block
inline analog::BlockParams core_params(uint32_t pulse_width, float mean) {
	const auto width = static_cast<float>(pulse_width & 0xFFF);
	return {.timbre = {width, width}, .colour = {mean, mean}, .shape = {0.f, 0.f}};
}

/// The saw: the accumulator's top 12 bits, a staircase of 4096 steps a cycle, dropping at the wrap
struct SawCore {
	struct Coeffs {
		float offset; ///< −mean, in the half range
	};
	static Coeffs coeffs(const analog::BlockParams& params) { return {.offset = -params.colour.start * kPerStep}; }
	template <class V>
	[[gnu::always_inline]] static V evaluate(const Coeffs& coeffs, const analog::Lanes<V>& x) {
		const V steps = x.phase.template ShiftRight<20>().template ConvertTo<float>();
		return V{coeffs.offset}.MultiplyAdd(steps, kPerStep);
	}
	static analog::EdgeList edges(const Coeffs& /*coeffs*/) {
		analog::EdgeList edges;
		edges.add({.phase = 0, .jump = -4095.f * kPerStep});
		return edges;
	}
};
static_assert(analog::OscillatorCore<SawCore>);

/// The pulse: high (4095) from the pulse width (of 4096 saw steps) to the cycle's end, low (0) before it. At width 0
/// it's high all cycle, which, less its mean, is silence
struct PulseCore {
	struct Coeffs {
		uint32_t edge; ///< Where it rises, UQ32
		float high;    ///< Its levels, less the mean, in the half range
		float low;
	};
	static Coeffs coeffs(const analog::BlockParams& params) {
		const float mean = params.colour.start;
		return {.edge = static_cast<uint32_t>(params.timbre.start) << 20,
		        .high = (4095.f - mean) * kPerStep,
		        .low = -mean * kPerStep};
	}
	template <class V>
	[[gnu::always_inline]] static V evaluate(const Coeffs& coeffs, const analog::Lanes<V>& x) {
		const auto high = x.phase >= analog::widen<analog::UintOf<V>>(analog::splat_here(coeffs.edge));
		return high.Select(V{coeffs.high}, V{coeffs.low});
	}
	static analog::EdgeList edges(const Coeffs& coeffs) {
		analog::EdgeList edges;
		if (coeffs.edge != 0) {
			edges.add({.phase = coeffs.edge, .jump = coeffs.high - coeffs.low});
			edges.add({.phase = 0, .jump = coeffs.low - coeffs.high});
		}
		return edges;
	}
};
static_assert(analog::OscillatorCore<PulseCore>);

/// The triangle: the accumulator's top bit folds the rest, which then rise and fall through 12 bits. It only turns, so
/// has no jumps to band limit (its corners would need a polyBLAMP, which the driver hasn't). A ring flips it at the
/// modulator's top bit (RingFlips, in oscillator.cpp): that's the ring's jumps, which are band limited
struct TriangleCore {
	static constexpr bool kSmooth = true; ///< No jumps (analog::kSmoothCore)
	struct Coeffs {
		float offset; ///< −mean, in the half range
	};
	static Coeffs coeffs(const analog::BlockParams& params) { return {.offset = -params.colour.start * kPerStep}; }
	template <class V>
	[[gnu::always_inline]] static V evaluate(const Coeffs& coeffs, const analog::Lanes<V>& x) {
		using U = analog::UintOf<V>;
		// All ones where the top bit's set, so the xor folds the second half back down: the top bit's then clear, so
		// the 12 bits under it are the whole value
		const U fold = x.phase.template As<int32_t>().template ShiftRight<31>().template As<uint32_t>();
		const V steps = (x.phase ^ fold).template ShiftRight<19>().template ConvertTo<float>();
		return V{coeffs.offset}.MultiplyAdd(steps, kPerStep);
	}
	/// The same for one phase, for a ring's jump
	static float at(const Coeffs& coeffs, uint32_t phase) {
		const uint32_t fold = static_cast<uint32_t>(static_cast<int32_t>(phase) >> 31);
		return coeffs.offset + (static_cast<float>((phase ^ fold) >> 19) * kPerStep);
	}
	static analog::EdgeList edges(const Coeffs& /*coeffs*/) { return {}; }
};
static_assert(analog::OscillatorCore<TriangleCore>);

/// Whether @p wave has a core here: the plain waves but noise. The combined waves (a sampled table, jumping all through
/// it) and noise stay on the SID's own renderer
constexpr bool has_core(Wave wave) {
	return wave == Wave::SAW || wave == Wave::PULSE || wave == Wave::TRIANGLE;
}

} // namespace deluge::dsp::fixed::sid
