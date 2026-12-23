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

/// @file
/// @brief fp::Decay: MI's decay envelope as a block-rate control kernel.
export module deluge.dsp.fp.envelope:decay;

import std.compat;
import deluge.dsp.core;

namespace deluge::dsp::fp::detail {
/// @brief @p base to the whole power @p exponent by repeated squaring: no library call.
[[nodiscard]] inline f32 power(f32 base, std::size_t exponent) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	f32 result = 1.F;
	while (exponent > 0) {
		if ((exponent & 1U) != 0) {
			result = result * base;
		}
		base = base * base;
		exponent >>= 1U;
	}
	return result;
}
} // namespace deluge::dsp::fp::detail

export namespace deluge::dsp::fp {

/// @brief A value set to 1 by a trigger and multiplied by (1 − rate) each sample: MI's DecayEnvelope, which MI
/// uses to modulate block-rate settings (TIMBRE, FM, MORPH), never in the audio path. A control kernel: `advance(n)`
/// returns the value after a block of n samples, and the owner reads it to set other kernels' ramp targets.
/// @details Heavily based on Mutable Instruments' code, copyright 2016 Emilie Gillet (MIT License). A @ref trigger
/// takes a sample offset: a trigger at offset o within the block sets 1 there and decays it over the block's n − o
/// remaining samples; one past the block waits for a later block. The powers are taken by repeated squaring.
struct Decay {
	using value_type = f32; ///< The envelope, in [0, 1].
	using step_type = f32;  ///< A control kernel's block is its step.

	/// @brief What the owner sets.
	struct Settings {
		f32 rate = 0.001F; ///< The decay per sample, clamped to [0, 1]; NaN takes 0.
	};

	/// @brief The kept fraction per sample.
	struct Coefficients {
		f32 keep = 1.F; ///< 1 − rate.
	};

	/// @brief The value and a pending trigger's offset (−1: none).
	struct State {
		f32 value = 0.F;      ///< The envelope.
		int64_t pending = -1; ///< Samples from the next block's start to a pending trigger, or −1.
	};

	/// @brief The kept fraction for @p settings.
	[[nodiscard]] static constexpr Coefficients coefficients(const Settings& settings) {
		const f32 rate = settings.rate >= 0.F ? std::min(settings.rate, 1.F) : 0.F;
		return {.keep = 1.F - rate};
	}

	/// @brief A trigger @p offset samples into the next block (later ones carry over); of this and a pending one, the
	/// earlier is kept, so the first of two triggers in a block lands on its sample.
	static constexpr void trigger(State& s, uint32_t offset) {
		s.pending = s.pending >= 0 ? std::min<int64_t>(s.pending, offset) : offset;
	}

	/// @brief Moves on by a block of @p n samples; returns the value after it.
	[[nodiscard]] [[gnu::always_inline]] static constexpr f32 advance(const Coefficients& c, State& s, std::size_t n) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const auto block = static_cast<int64_t>(n);
		if (s.pending >= 0 && s.pending < block) {
			s.value = detail::power(c.keep, static_cast<std::size_t>(block - s.pending));
			s.pending = -1;
		}
		else {
			s.value = s.value * detail::power(c.keep, n);
			s.pending = s.pending >= 0 ? s.pending - block : s.pending;
		}
		return s.value;
	}
};

static_assert(control_kernel<Decay>);

} // namespace deluge::dsp::fp
