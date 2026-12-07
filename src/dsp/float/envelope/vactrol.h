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
#include "dsp/core/mode.h"
#include "dsp/core/pack_f32.h"
#include "dsp/core/sample.h"
#include "dsp/float/math/countdown.h"
#include "dsp/float/math/events.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <tuple>
#include <type_traits>

/// @file
/// @brief fp::Vactrol: MI's low-pass gate envelope (LPGEnvelope) run per sample, in float, written once over its
/// value type.
namespace deluge::dsp::fp {

namespace detail {
/// @brief @p x^(1/@p n) in double by Newton's method, for constants: no library call.
[[nodiscard]] consteval double nth_root(double x, int n) {
	double y = 1.0;
	for (int i = 0; i < 100; ++i) {
		double p = 1.0;
		for (int k = 0; k < n - 1; ++k) {
			p *= y;
		}
		y = y - (((p * y) - x) / (static_cast<double>(n) * p));
	}
	return y;
}
} // namespace detail

/// @brief The vactrol's state s in [0, 1], following a target through a one-pole that rises fast and falls by a short
/// decay plus a tail that lengthens as s falls. A processor: in LEVEL its input is the target (clamped to [0, 1], NaN
/// taking 0); in PING the input is ignored and a @ref trigger starts a linear rise by `attack` per sample to 1, after
/// which the target is 0. Its output is s, which drives an fp::LowPassGate.
/// @details Heavily based on Mutable Instruments' code, copyright 2016 Emilie Gillet (MIT License): MI's
/// LPGEnvelope, which MI steps once per 12-sample block; here once per sample. The rising coefficient is MI's
/// 0.6 per block taken to one sample, 1 − 0.4^(1/12); the falling one is short_decay + (1 − s⁴)·decay_tail, MI's
/// formula held to [0, 1], whose rates (and attack) the model layer computes from MI's voice formulas with a block
/// size of 1.
/// A trigger fires at its sample offset through a @ref Countdown; a retrigger mid-decay rises from where s is. LEVEL
/// ignores triggers and leaves the countdown where it is, so one sent in LEVEL counts down once the mode is PING.
struct Vactrol {
	using value_type = f32; ///< A sample.
	using step_type = f32;  ///< One step per sample.

	/// MI's rising coefficient, 0.6 per 12-sample block, per sample: 1 − 0.4^(1/12).
	static constexpr f32 kRise = static_cast<f32>(1.0 - detail::nth_root(0.4, 12));

	/// @brief What drives the target.
	enum class Mode : uint8_t {
		PING,  ///< A trigger's linear rise to 1, then 0.
		LEVEL, ///< The input.
	};
	using Modes = ModeList<Mode::PING, Mode::LEVEL>;

	/// @brief What the owner sets, once per block: per-sample rates.
	struct Settings {
		f32 attack = 0.01F;      ///< PING's rise per sample, clamped to (0, 1]; NaN, 0 and below take 1 (an instant
		                         ///< rise): a rate of 0 would hold a triggered gate open forever.
		f32 short_decay = 0.01F; ///< The falling coefficient's base, clamped to [0, 1]; NaN takes 0.
		f32 decay_tail = 0.F;    ///< Its tail at s = 0, clamped so short_decay + decay_tail is in [0, 1]; NaN takes
		                         ///< 0. MI's is negative: the tail minus short_decay, so the coefficient shrinks as
		                         ///< s falls.
		Mode mode = Mode::PING;  ///< What drives the target.
	};

	/// @brief The clamped rates, over V.
	template <class V>
	struct CoefficientsT {
		V attack{};             ///< PING's rise per sample.
		V short_decay{};        ///< The falling coefficient's base.
		V decay_tail{};         ///< Its tail.
		Mode mode = Mode::PING; ///< Shared by every lane.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields =
		    std::tuple{&CoefficientsT::attack, &CoefficientsT::short_decay, &CoefficientsT::decay_tail};
	};
	using Coefficients = CoefficientsT<f32>;

	/// @brief The vactrol's state, PING's rise flag and the trigger's countdown, over V. StateT{} is at rest.
	template <class V>
	struct StateT {
		V level{};                   ///< s, in [0, 1].
		V rising{};                  ///< 1 while PING rises, else 0.
		V countdown{kCountdownIdle}; ///< Samples to a pending trigger (see Countdown).
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields = std::tuple{&StateT::level, &StateT::rising, &StateT::countdown};
	};
	using State = StateT<f32>;

	/// @brief The clamped rates.
	[[nodiscard]] static Coefficients coefficients(const Settings& settings) {
		const f32 short_decay = unit(settings.short_decay);
		// The falling coefficient short_decay + (1 − s⁴)·decay_tail is linear in (1 − s⁴) ∈ [0, 1], so holding both its
		// ends, short_decay and short_decay + decay_tail, to [0, 1] holds it there for every s: step needs no clamp.
		return {.attack = settings.attack > 0.F ? std::min(settings.attack, 1.F) : 1.F,
		        .short_decay = short_decay,
		        .decay_tail = std::isnan(settings.decay_tail)
		                          ? 0.F
		                          : std::clamp(settings.decay_tail, -short_decay, 1.F - short_decay),
		        .mode = settings.mode};
	}

	/// @brief A ping, @p offset samples into the next block (later ones carry over); of this and a pending one, the
	/// earlier is kept (Countdown::arm).
	static void trigger(State& s, uint32_t offset) { Countdown<f32>::arm(s.countdown, offset); }

	/// @brief One sample over V: s after the step.
	template <Mode M, class V>
	[[nodiscard]] [[gnu::always_inline]] static V step(const CoefficientsT<V>& c, const EmptyBlock& /*b*/, StateT<V>& s,
	                                                   std::type_identity_t<V> x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const V zero{0.F};
		const V one{1.F};
		V target{};
		if constexpr (M == Mode::PING) {
			const auto fire = Countdown<V>::fires(s.countdown);
			const auto rising = select(fire, one, s.rising) > V{0.5F};
			const V raised = s.level + c.attack;
			const auto topped = detail::both(rising, raised >= one);
			s.level = select(rising, select(topped, one, raised), s.level);
			s.rising = select(rising, select(topped, zero, one), zero);
			target = select(s.rising > V{0.5F}, s.level, zero);
		}
		else {
			target = level_target(x);
		}
		return follow(c, s.level, target);
	}

	/// @brief One lane's block (see @ref has_mono_block), bit for bit the loop of step. In LEVEL, each chunk's targets
	/// are clamped four samples a pack, all read before any output is written (so @p x may be @p out), then the
	/// one-pole follows them; PING, which ignores its input, is the loop of step.
	template <Mode M>
	static void mono_block(const Coefficients& c, const EmptyBlock& b, State& s, f32* out, std::ptrdiff_t n,
	                       const f32* x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		if constexpr (M == Mode::PING) {
			for (std::ptrdiff_t i = 0; i < n; ++i) {
				out[i] = step<M, f32>(c, b, s, x[i]);
			}
		}
		else {
			using P = Pack<f32, 4>;
			constexpr std::ptrdiff_t kChunk = 32;
			// Scratch, left uninitialised: each chunk writes every entry it reads.
			// NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init)
			alignas(16) std::array<f32, kChunk> target;
			f32 level = s.level;
			for (std::ptrdiff_t base = 0; base < n; base += kChunk) {
				const std::ptrdiff_t m = std::min(kChunk, n - base);
				std::ptrdiff_t i = 0;
				for (; i + 4 <= m; i += 4) {
					level_target(P::load(x + base + i)).store(&target[i]);
				}
				for (; i < m; ++i) {
					target[i] = level_target(x[base + i]);
				}
				for (std::ptrdiff_t k = 0; k < m; ++k) {
					out[base + k] = follow(c, level, target[k]);
				}
			}
			s.level = level;
		}
	}

private:
	/// @brief LEVEL's target from its input @p x, over V: @p x within [0, 1], NaN taking 0.
	template <class V>
	[[nodiscard]] [[gnu::always_inline]] static V level_target(V x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const V zero{0.F};
		return min(select(x > zero, x, zero), V{1.F});
	}

	/// @brief The one-pole: @p level moved towards @p target, quickly up and by the s-dependent fall down; returns it.
	template <class V>
	[[nodiscard]] [[gnu::always_inline]] static V follow(const CoefficientsT<V>& c, V& level, V target) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const V zero{0.F};
		const V one{1.F};
		const V error = target - level;
		const V level_2 = level * level;
		const V level_4 = level_2 * level_2;
		// In [0, 1] by coefficients(), so no setting can make the one-pole overshoot or run away.
		const V falling = c.short_decay + ((one - level_4) * c.decay_tail);
		const V coefficient = select(error > zero, V{kRise}, falling);
		level = level + (coefficient * error);
		return level;
	}

	/// @brief @p x within [0, 1], NaN taking 0.
	[[nodiscard]] static f32 unit(f32 x) { return x >= 0.F ? std::min(x, 1.F) : 0.F; }
};

static_assert(processor_kernel<Vactrol>);

} // namespace deluge::dsp::fp
