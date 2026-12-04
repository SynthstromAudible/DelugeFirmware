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
#include "dsp/float/osc/u32_pack.h"

#include <array>
#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>

/// @file
/// @brief The rotated wavetable's arithmetic (the wavetable design §1.2, §2.2, §2.4): one cycle is the segment through
/// (½, position) at angle θ, u = phase − ½, x = ½ + u·cos θ (an integer offset added to the phase, so x is the phase
/// exactly at θ = 0), y = position + u·sin θ mirrored into [0, 1]; and the wrap events a BLEP fix-up corrects.
namespace deluge::dsp::fp::wavetable {

namespace detail {
[[nodiscard]] [[gnu::always_inline]] inline f32 lower_of(f32 a, f32 b) {
	return std::min(a, b);
}
template <std::size_t N>
[[nodiscard]] [[gnu::always_inline]] inline Pack<f32, N> lower_of(Pack<f32, N> a, Pack<f32, N> b) {
	return min(a, b);
}
} // namespace detail

/// @brief @p y reflected into [0, 1], for y in [−1, 2]: min(|y|, 2 − |y|). Exact everywhere (2 − |y| by Sterbenz on
/// [1, 2]), so y in [0, 1] comes back bit for bit and a rotated read at θ = 0 is the flat read.
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline V mirror_unit(V y) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const V a = abs(y);
	return detail::lower_of(a, V{2.f} - a);
}

/// @brief @p cycles in (−127, 127) as a wrapped phase: phase_of without its clamp, which a rotation's |u·(cos θ − 1)|
/// ≤ 1 never reaches (two compares and selects a sample saved; the same result in range).
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline U32Of<V> small_phase_of(V cycles) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	if constexpr (std::same_as<V, f32>) {
		return static_cast<uint32_t>(static_cast<int32_t>(cycles * 16777216.f)) << 8;
	}
	else {
		const V scaled = cycles * V{16777216.f};
		const auto ints = __builtin_convertvector(scaled.v, dsp::detail::I32Lanes<kLanesOf<V>>);
		return U32Of<V>{std::bit_cast<dsp::detail::U32Lanes<kLanesOf<V>>>(ints) << 8};
	}
}

/// @brief The rotated read's phase: `phase + phase_of(u · (cos θ − 1))`, u = to_unit(phase) − ½; exactly @p phase when
/// @p cos_minus_1 is 0.
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline U32Of<V> rotated_x(U32Of<V> phase, V cos_minus_1) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const V u = to_unit(phase) - V{0.5f};
	return phase + small_phase_of<V>(u * cos_minus_1);
}

/// @brief The rotated read's frame position: `mirror_unit(position + u · sin θ)`; exactly @p position (in [0, 1])
/// when @p sin is 0.
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline V rotated_y(U32Of<V> phase, V position, V sin) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const V u = to_unit(phase) - V{0.5f};
	return mirror_unit(mul_add(position, u, sin));
}

/// @brief Whether a phase step from @p prev to @p now wraps, by the shortest signed step: +1 forward (the step is
/// positive and the sum overflowed), −1 backward (negative and underflowed), 0 otherwise.
[[nodiscard]] inline int wrap_kind(uint32_t prev, uint32_t now) {
	const auto step = static_cast<int32_t>(now - prev);
	if (step > 0 && now < prev) {
		return 1;
	}
	if (step < 0 && now > prev) {
		return -1;
	}
	return 0;
}

/// @brief Whether any lane's step from @p prev to @p now wraps (wrap_kind ≠ 0), without a branch per lane: the step
/// wrapped exactly when "now below prev" and "the step is negative" disagree.
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline bool any_wrap(U32Of<V> prev, U32Of<V> now) {
	using P = U32Of<V>;
	if constexpr (std::same_as<P, uint32_t>) {
		return wrap_kind(prev, now) != 0;
	}
	else {
		const P one{uint32_t{1}};
		const P zero{uint32_t{0}};
		const P below = select(now < prev, one, zero);
		const P negative = (now - prev) >> 31;
		// below + negative is 1 exactly on a wrap (forward: below, positive step; backward: above, negative step).
		return any((below + negative - one) < one);
	}
}

/// @brief All ones in each lane whose step from @p prev to @p now wraps (wrap_kind ≠ 0), else 0: or-able across
/// samples, so a loop can test for any wrap once per group instead of moving a mask to a core register every sample.
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline U32Of<V> wrap_mask(U32Of<V> prev, U32Of<V> now) {
	using P = U32Of<V>;
	const P below = select(now < prev, P{~uint32_t{0}}, P{uint32_t{0}});
	const P negative = P{uint32_t{0}} - ((now - prev) >> 31);
	return below ^ negative;
}

/// @brief Whether any lane of @p mask is set.
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline bool any_set(U32Of<V> mask) {
	return any(U32Of<V>{uint32_t{0}} < mask);
}

/// @brief The fraction of a wrapping step from @p prev to @p now that falls after the wrap, in [0, 1] (0 when it lands
/// exactly on the boundary): the distance past the boundary over the step's length.
[[nodiscard]] inline f32 wrap_tau(uint32_t prev, uint32_t now) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const auto step = static_cast<int32_t>(now - prev);
	const uint32_t length = step >= 0 ? static_cast<uint32_t>(step) : 0U - static_cast<uint32_t>(step);
	const uint32_t past = step >= 0 ? now : 0U - now;
	return static_cast<f32>(past) / static_cast<f32>(length);
}

/// @brief One wrap: where it fell and how its step is corrected.
struct WrapEvent {
	uint16_t index; ///< The render sample whose read wrapped.
	uint8_t lane;   ///< The lane.
	int8_t sign;    ///< +1 forward, −1 backward: the step's height is D · sign.
	f32 tau;        ///< wrap_tau: the fraction of the step after the wrap.
	f32 weight;     ///< The read's share of the output (a blend's wet or dry weight; 1 alone).
	f32 y;          ///< The frame position the read used at that sample: the step's height is taken there.
};

/// @brief A span's wrap events, at most kPerLane per lane; later ones are dropped (the first kept).
template <std::size_t Lanes>
struct WrapEvents {
	static constexpr std::size_t kPerLane = 16; ///< Events kept per lane per span.

	/// @brief Records @p e for @p lane, unless the lane's list is full.
	void add(uint8_t lane, WrapEvent e) {
		if (count_[lane] < kPerLane) {
			events_[lane][count_[lane]++] = e;
		}
	}
	/// @brief Events recorded for @p lane.
	[[nodiscard]] std::size_t count(uint8_t lane) const { return count_[lane]; }
	/// @brief @p lane's events, in the order recorded.
	[[nodiscard]] std::span<const WrapEvent> of(uint8_t lane) const {
		return std::span<const WrapEvent>{events_[lane]}.first(count_[lane]);
	}
	/// @brief Empties every lane.
	void clear() { count_ = {}; }

private:
	// Left uninitialised: only the counts say which entries hold events, and zeroing ~1 KB a list on every render
	// cost cycles the read needs.
	// NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init)
	std::array<std::array<WrapEvent, kPerLane>, Lanes> events_;
	std::array<std::size_t, Lanes> count_{};
};

} // namespace deluge::dsp::fp::wavetable
