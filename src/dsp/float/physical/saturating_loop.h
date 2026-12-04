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

#include "dsp/core/kernel.h"
#include "dsp/core/pack_f32.h"
#include "dsp/core/sample.h"
#include "dsp/float/delay/delay_line.h"
#include "dsp/float/math/detail.h"
#include "dsp/float/math/param_ramp.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <tuple>
#include <type_traits>

/// @file
/// @brief fp::SaturatingLoop: the layered drum's string loop, a saturating delay line with an inverted centre tap, over
/// a line its owner holds.
namespace deluge::dsp::fp {

/// @brief The layered drum's string: one line read at the period D through @ref detail::cubic_clip and written back
/// with the input, and a tap at D/2 added to the output. A processor over owner-held Memory, one line per lane.
/// @details Per sample, in this order:
/// ```
/// x   = cubic_clip(loop_gain · L[D])     # linear read
/// L  ← input + x                          # write
/// out = x + tap_gain · L[D/2]             # read after the write, so it can see this sample
/// ```
/// It rings at fs/D (D is the whole loop: read before the write). A negative tap gain sums the line half a period
/// apart in antiphase for the even harmonics, so it notches them: a hollow string. The clip bounds the
/// loop, so even unity gain with a held full-scale input stays within ±0.875 in the loop.
///
/// D and D/2 glide, and the tap gain glides, as the layered drum's resonators glide: each block re-aims a per-sample
/// step of (target − value)·min(1/τ, 1/n). The loop gain is set per block. A lane with nothing written (fresh, or
/// parked) starts every glide at its target.
///
/// **Unwritten memory.** Each lane counts the samples written (`filled`) and reads a tap older than that as 0.
///
/// **The line.** D is held to [4, line_length − 4] per block and, per sample, to the Memory's own line.
template <delay::Layout L = delay::Layout::CONTIGUOUS>
struct SaturatingLoop {
	using value_type = f32; ///< A sample.
	using step_type = f32;  ///< One step per sample.

	/// @brief The owner's line.
	struct Memory {
		delay::Line line; ///< The loop's line: at least the longest period plus 4.
		/// Whether the line is there and its indices are exact in a float.
		[[nodiscard]] bool valid() const {
			constexpr uint32_t kLongest = 1U << 22;
			return line.data != nullptr && line.length >= 8 && line.length <= kLongest;
		}
	};

	/// @brief What the owner sets, once per block. NaN takes each lower bound.
	struct Settings {
		f32 frequency = 100.f / 48000.f;   ///< 1/D: f0/fs, the period D held to [4, line_length − 4].
		f32 loop_gain = 0.998f;            ///< The gain into the clip, [0, 1].
		f32 tap_gain = -0.5f;              ///< The centre tap's gain, [−1, 0].
		f32 period_glide_samples = 7680.f; ///< D's glide time constant in samples, at least 1.
		f32 gain_glide_samples = 480.f;    ///< The tap gain's glide time constant in samples, at least 1.
		f32 line_length = 2400.f;          ///< Memory::line's length, [8, 2^22].
	};

	/// @brief The block's targets, over V.
	template <class V>
	struct CoefficientsT {
		V period{};       ///< D's target.
		V loop_gain{};    ///< The loop gain.
		V tap_gain{};     ///< The tap gain's target.
		V period_glide{}; ///< 1/τ of D.
		V gain_glide{};   ///< 1/τ of the tap gain.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields =
		    std::tuple{&CoefficientsT::period, &CoefficientsT::loop_gain, &CoefficientsT::tap_gain,
		               &CoefficientsT::period_glide, &CoefficientsT::gain_glide};
	};
	using Coefficients = CoefficientsT<f32>;

	/// @brief The glides' current values, the line's write index and fill count, over V. StateT{} is silent with
	/// nothing written.
	template <class V>
	struct StateT {
		V period{};      ///< D, gliding.
		V tap_gain{};    ///< The tap gain, gliding.
		V write_index{}; ///< The line's write index.
		V filled{};      ///< Samples written, up to the line's length.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields =
		    std::tuple{&StateT::period, &StateT::tap_gain, &StateT::write_index, &StateT::filled};
	};
	using State = StateT<f32>;

	/// @brief The glides' per-sample steps, over V.
	template <class V>
	struct BlockT {
		V period;   ///< D's step.
		V tap_gain; ///< The tap gain's step.
	};
	using Block = BlockT<f32>;

	/// @brief The clamped settings.
	[[nodiscard]] static Coefficients coefficients(const Settings& settings) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const f32 length = clamp(settings.line_length, 8.f, 4194304.f);
		const f32 longest = length - 4.f;
		// The frequency's lower bound is the longest period's; NaN takes it.
		const f32 f = clamp(settings.frequency, 1.f / longest, 0.25f);
		return {.period = clamp(1.f / f, 4.f, longest),
		        .loop_gain = clamp(settings.loop_gain, 0.f, 1.f),
		        .tap_gain = clamp(settings.tap_gain, -1.f, 0.f),
		        .period_glide = 1.f / clamp(settings.period_glide_samples, 1.f, 1e9f),
		        .gain_glide = 1.f / clamp(settings.gain_glide_samples, 1.f, 1e9f)};
	}

	/// @brief The glides' steps for a block of @p n samples, never passing their targets. A lane with nothing written
	/// starts at the targets.
	template <class V>
	[[nodiscard]] static BlockT<V> prepare(const CoefficientsT<V>& c, StateT<V>& s, std::size_t n) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const auto fresh = s.filled < V{1.f};
		s.period = select(fresh, c.period, s.period);
		s.tap_gain = select(fresh, c.tap_gain, s.tap_gain);
		const V block{ramp_inverse(n)};
		return {.period = (c.period - s.period) * min(c.period_glide, block),
		        .tap_gain = (c.tap_gain - s.tap_gain) * min(c.gain_glide, block)};
	}

	/// @brief One sample over V: excitation @p x.
	template <class V>
	[[nodiscard]] [[gnu::always_inline]] static V step(const CoefficientsT<V>& c, const BlockT<V>& b, StateT<V>& s,
	                                                   std::type_identity_t<V> x, const Memory& m) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const V one{1.f};
		const V length{static_cast<f32>(m.line.length)};
		const V d = min(max(ramp_next(s.period, b.period), V{4.f}), length - V{4.f});
		const V tap_gain = ramp_next(s.tap_gain, b.tap_gain);
		// Taps older than the samples written read 0 (ages 1 … filled before the write, 0 … filled after it); a full
		// line has written them all.
		const V oldest = select(s.filled >= length, length, s.filled);

		const V y = detail::cubic_clip(c.loop_gain * delay::read_linear_written<L>(m.line, s.write_index, d, oldest));
		delay::write<L>(m.line, s.write_index, detail::finite_or_zero(x) + y);
		const V centre = delay::read_linear_written<L>(m.line, s.write_index, d * V{0.5f}, oldest);
		const V out = y + (tap_gain * centre);
		s.write_index = delay::step_back(m.line, s.write_index);
		s.filled = min(s.filled + one, length);
		return out;
	}

private:
	/// @p x clamped to [@p lo, @p hi]; NaN takes @p lo.
	[[nodiscard]] static f32 clamp(f32 x, f32 lo, f32 hi) { return std::min(x >= lo ? x : lo, hi); }
};

} // namespace deluge::dsp::fp
