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
/// @brief fp::FeedbackComb: a recursive comb with a gliding fractional delay, over a line its owner holds.
namespace deluge::dsp::fp {

/// @brief y = x + g·y[n − D]: the layered drum's string input comb. A processor over owner-held Memory, one line per
/// lane.
/// @details The delay D is read linearly (Hermite would change the loop's loss) and glides as
/// the layered drum's resonators glide: each block re-aims a per-sample step of (target − D)/τ, τ = `glide_samples` (or
/// the block's length, if longer, so a short τ reaches the target at the block's end rather than overshooting it). The
/// feedback g is set per block, unglided. A lane with nothing written yet (fresh, or parked)
/// starts its delay at the target.
///
/// **Unwritten memory.** Each lane counts the samples written (`filled`, up to the line's length) and reads a tap
/// older than that as 0, so neither memory the owner never zeroed nor a parked lane's old note is heard.
///
/// **The line.** D is held to [1, line_length − 4] per block and, per sample, to the Memory's own line, so a
/// Settings::line_length longer than the line given can't read outside it.
template <delay::Layout L = delay::Layout::CONTIGUOUS>
struct FeedbackComb {
	using value_type = f32; ///< A sample.
	using step_type = f32;  ///< One step per sample.

	/// @brief The owner's line.
	struct Memory {
		delay::Line line; ///< The comb's line.
		/// Whether the line is there and its indices are exact in a float.
		[[nodiscard]] bool valid() const {
			constexpr uint32_t kLongest = 1U << 22;
			return line.data != nullptr && line.length >= 8 && line.length <= kLongest;
		}
	};

	/// @brief What the owner sets, once per block. NaN takes each lower bound.
	struct Settings {
		f32 delay = 96.f;          ///< D in samples, [1, line_length − 4].
		f32 feedback = 0.5f;       ///< g, [−0.999, 0.999].
		f32 glide_samples = 480.f; ///< The delay's glide time constant τ in samples, at least 1.
		f32 line_length = 256.f;   ///< Memory::line's length, [8, 2^22].
	};

	/// @brief The block's targets, over V.
	template <class V>
	struct CoefficientsT {
		V delay{};    ///< D's target.
		V feedback{}; ///< g.
		V glide{};    ///< 1/τ.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields =
		    std::tuple{&CoefficientsT::delay, &CoefficientsT::feedback, &CoefficientsT::glide};
	};
	using Coefficients = CoefficientsT<f32>;

	/// @brief The delay's current value, the line's write index and fill count, over V. StateT{} is a silent comb with
	/// nothing written.
	template <class V>
	struct StateT {
		V delay{};       ///< D, gliding.
		V write_index{}; ///< The line's write index.
		V filled{};      ///< Samples written, up to the line's length.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields = std::tuple{&StateT::delay, &StateT::write_index, &StateT::filled};
	};
	using State = StateT<f32>;

	/// @brief The glide's per-sample step, over V.
	template <class V>
	struct BlockT {
		V delay; ///< D's step.
	};
	using Block = BlockT<f32>;

	/// @brief The clamped settings.
	[[nodiscard]] static Coefficients coefficients(const Settings& settings) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const f32 length = clamp(settings.line_length, 8.f, 4194304.f);
		const f32 tau = settings.glide_samples >= 1.f ? settings.glide_samples : 1.f;
		return {.delay = clamp(settings.delay, 1.f, length - 4.f),
		        .feedback = clamp(settings.feedback, -0.999f, 0.999f),
		        .glide = 1.f / tau};
	}

	/// @brief The glide's step for a block of @p n samples: (target − D)·min(1/τ, 1/n), so it never passes the
	/// target. A lane with nothing written starts at the target.
	template <class V>
	[[nodiscard]] static BlockT<V> prepare(const CoefficientsT<V>& c, StateT<V>& s, std::size_t n) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		s.delay = select(s.filled < V{1.f}, c.delay, s.delay);
		return {.delay = (c.delay - s.delay) * min(c.glide, V{ramp_inverse(n)})};
	}

	/// @brief One sample over V: input @p x.
	template <class V>
	[[nodiscard]] [[gnu::always_inline]] static V step(const CoefficientsT<V>& c, const BlockT<V>& b, StateT<V>& s,
	                                                   std::type_identity_t<V> x, const Memory& m) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const V one{1.f};
		const V length{static_cast<f32>(m.line.length)};
		const V d = min(max(s.delay, one), length - V{2.f});
		s.delay = s.delay + b.delay;
		// Taps older than the samples written read 0; a full line has written them all.
		const V oldest = select(s.filled >= length, length, s.filled);
		const V y =
		    detail::finite_or_zero(x) + (c.feedback * delay::read_linear_written<L>(m.line, s.write_index, d, oldest));
		delay::write<L>(m.line, s.write_index, y);
		s.write_index = delay::step_back(m.line, s.write_index);
		s.filled = min(s.filled + one, length);
		return y;
	}

private:
	/// @p x clamped to [@p lo, @p hi]; NaN takes @p lo.
	[[nodiscard]] static f32 clamp(f32 x, f32 lo, f32 hi) { return std::min(x >= lo ? x : lo, hi); }
};

} // namespace deluge::dsp::fp
