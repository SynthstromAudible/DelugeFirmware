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
/// @brief fp::GrainEnvelope: the grain envelope of MI's swarm engine as a block-rate control kernel.
export module deluge.dsp.fp.envelope:grain_envelope;

import std.compat;
import deluge.dsp.core;
import deluge.dsp.fp.math;

export namespace deluge::dsp::fp {

/// @brief A grain envelope's two outputs, from one state: the grain's amplitude and its frequency control.
struct GrainControl {
	f32 amplitude = 0.F;       ///< The grain's amplitude, in [0, 1].
	f32 frequency_ratio = 0.F; ///< MI's frequency(): the grain's pitch control, about [−1, 1].
};

/// @brief Grains of random length and pitch, started at a density or in a burst: MI's swarm GrainEnvelope, stepped
/// once per owner block. A control kernel: `advance(n)` moves on by a block and returns {amplitude, frequency_ratio},
/// which the model layer turns into its swarm oscillators' amplitude and frequency targets.
/// @details Heavily based on Mutable Instruments' code, copyright 2016 Emilie Gillet (MIT License): MI's
/// swarm_engine.h GrainEnvelope::Step, frequency() and amplitude(), its sine read by @ref sine_unit. `rate` is per
/// sample and advances the grain phase by rate·n per block, so a grain's density matches MI's at any block size;
/// grains start on block boundaries, so a model wanting finer grains runs this on shorter blocks. The amplitude's
/// smoothing steps once per block, as MI's does per 12-sample block. Each grain start draws exactly two values (its
/// interval and its length) from the State's own xorshift (13, 17, 5), seeded from `seed` (0 taken as 1) on the first
/// advance, as fp::Drift is: Control passes no Context. A @ref start_burst at a sample offset starts a burst on the
/// block that holds it.
struct GrainEnvelope {
	using value_type = GrainControl; ///< Amplitude and frequency control.
	using step_type = GrainControl;  ///< A control kernel's block is its step.

	/// @brief What the owner sets.
	struct Settings {
		f32 rate = 0.001F;       ///< The grain density per sample, clamped to [0, 1]; NaN takes 0.
		bool burst_mode = false; ///< MI's burst mode: grains shorten by a random fraction rather than restart.
		f32 size_ratio = 0.5F; ///< Below 1, overlapping glissandi; from 1, separate grains. Clamped to [0, 1e4]; NaN 0.
		uint32_t seed = 1;     ///< The xorshift's seed; 0 is taken as 1.
	};

	/// @brief The clamped settings.
	struct Coefficients {
		f32 rate = 0.F;          ///< Density per sample.
		bool burst_mode = false; ///< Burst mode.
		f32 size_ratio = 0.F;    ///< The size ratio.
		uint32_t seed = 1;       ///< The seed, nonzero.
	};

	/// @brief MI's envelope state, the xorshift's word (0 until seeded) and a pending burst's offset.
	struct State {
		f32 from = 0.F;                ///< The grain's starting pitch control.
		f32 interval = 1.F;            ///< Its glide.
		f32 phase = 1.F;               ///< Its phase; from 1, the next advance starts a grain.
		f32 fm = 0.F;                  ///< Its rate multiplier.
		f32 amplitude = 0.5F;          ///< The smoothed amplitude.
		f32 previous_size_ratio = 0.F; ///< The last advance's size ratio.
		f32 filter_coefficient = 0.F;  ///< The amplitude smoothing's boost after a size-ratio crossing.
		uint32_t rng = 0;              ///< The xorshift's word; 0 until the first advance seeds it.
		int64_t pending = -1;          ///< Samples to a pending burst, or −1.
	};

	/// @brief The clamped settings.
	[[nodiscard]] static constexpr Coefficients coefficients(const Settings& settings) {
		return {.rate = settings.rate >= 0.F ? std::min(settings.rate, 1.F) : 0.F,
		        .burst_mode = settings.burst_mode,
		        .size_ratio = settings.size_ratio >= 0.F ? std::min(settings.size_ratio, 1e4F) : 0.F,
		        .seed = settings.seed == 0 ? 1U : settings.seed};
	}

	/// @brief Starts a burst on the block holding sample @p offset of the next block (later ones carry over); of this
	/// and a pending burst, the earlier is kept.
	static constexpr void start_burst(State& s, uint32_t offset) {
		s.pending = s.pending >= 0 ? std::min<int64_t>(s.pending, offset) : offset;
	}

	/// @brief Moves on by a block of @p n samples; returns the grain's amplitude and frequency control.
	[[nodiscard]] static constexpr GrainControl advance(const Coefficients& c, State& s, std::size_t n) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		if (s.rng == 0) {
			s.rng = c.seed;
		}
		const auto block = static_cast<int64_t>(n);
		const bool start = s.pending >= 0 && s.pending < block;
		if (start) {
			s.pending = -1;
		}
		else if (s.pending >= 0) {
			s.pending = s.pending - block;
		}

		bool randomize = false;
		if (start) {
			s.phase = 0.5F;
			s.fm = 16.F;
			randomize = true;
		}
		else {
			s.phase = s.phase + ((c.rate * static_cast<f32>(n)) * s.fm);
			if (s.phase >= 1.F) {
				s.phase = s.phase - static_cast<f32>(static_cast<int32_t>(s.phase));
				randomize = true;
			}
		}
		if (randomize) {
			s.from = s.from + s.interval;
			s.interval = draw(s) - s.from;
			s.fm = c.burst_mode ? s.fm * (0.8F + (0.2F * draw(s))) : 0.5F + (1.5F * draw(s));
		}

		const f32 frequency = c.size_ratio < 1.F ? (2.F * (s.from + (s.interval * s.phase))) - 1.F : s.from;
		f32 target = 1.F;
		if (c.size_ratio >= 1.F) {
			const f32 phase = std::clamp((s.phase - 0.5F) * c.size_ratio, -1.F, 1.F);
			target = 0.5F * (sine_unit((0.5F * phase) + 1.25F) + 1.F);
		}
		if ((c.size_ratio >= 1.F) != (s.previous_size_ratio >= 1.F)) {
			s.filter_coefficient = 0.5F;
		}
		s.filter_coefficient = s.filter_coefficient * 0.95F;
		s.previous_size_ratio = c.size_ratio;
		s.amplitude = s.amplitude + ((0.5F - s.filter_coefficient) * (target - s.amplitude));
		return {.amplitude = s.amplitude, .frequency_ratio = frequency};
	}

private:
	/// @brief One xorshift step; its top 24 bits as a uniform draw in [0, 1).
	[[nodiscard]] static constexpr f32 draw(State& s) {
		s.rng ^= s.rng << 13U;
		s.rng ^= s.rng >> 17U;
		s.rng ^= s.rng << 5U;
		return static_cast<f32>(s.rng >> 8U) * 0x1p-24F;
	}
};

static_assert(control_kernel<GrainEnvelope>);

} // namespace deluge::dsp::fp
