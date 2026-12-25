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
/// @brief dsp::U32Pack: N u32 lanes on one NEON register, the float oscillators' phase and table-index type, and the
/// conversions between it and f32.
/// @details Phase is UQ0.32 cycles: 2^32 is one cycle, so a sum wraps for free and `phase × k` is the k-th harmonic's
/// phase for free. The integer operations need no float pragma; the conversions to and from f32 are exact as each one's
/// documentation says, so a lane's result is the scalar's bit for bit. It is its own type rather than a specialisation
/// of Pack<uint32_t, N>, whose lane-array form the fixed-point lanes' raw conversions use.
export module deluge.dsp.vector:u32_pack;

import std.compat;
import deluge.dsp.core;
import argon;
import deluge.base.contract;
import :pack_f32;

export namespace deluge::dsp {

/// @brief N u32 lanes on one NEON register, as Argon's vector: a phase per voice, or a table index per voice.
template <std::size_t N>
requires(N == 2 || N == 4)
struct U32Pack {
	using Vector = dsp::ArgonU32<N>;         ///< The Argon vector.
	static constexpr std::size_t kLanes = N; ///< The lanes.
	Vector v;                                ///< The lanes.

	U32Pack() = default;
	/// @brief @p x in every lane: a scalar operand broadcasts, as it does in a step written over V.
	template <std::same_as<uint32_t> U>
	// A scalar converts implicitly, so that one expression compiles for a scalar and for a pack.
	// NOLINTNEXTLINE(google-explicit-constructor,cppcoreguidelines-explicit-constructor,hicpp-explicit-conversions)
	[[gnu::always_inline]] U32Pack(U x) : v{x} {}
	/// @brief The lanes of @p x.
	[[gnu::always_inline]] explicit U32Pack(Vector x) : v{x} {}

	/// @brief Lanes 0 … N−1 from @p lanes, in order.
	template <std::same_as<uint32_t>... L>
	requires(sizeof...(L) == N)
	[[nodiscard]] [[gnu::always_inline]] static U32Pack of(L... lanes) {
		return U32Pack{Vector{lanes...}};
	}
	/// @brief Lane @p i.
	[[nodiscard]] [[gnu::always_inline]] uint32_t get(std::size_t i) const { return v.GetLane(i).Get(); }
	/// @brief Sets lane @p i to @p x.
	[[gnu::always_inline]] void set(std::size_t i, uint32_t x) { v = v.GetLane(i).Set(x); }

	/// @brief @p a + @p b in each lane, wrapping.
	[[nodiscard]] [[gnu::always_inline]] friend U32Pack operator+(U32Pack a, U32Pack b) {
		return U32Pack{a.v.Add(b.v)};
	}
	/// @brief @p a − @p b in each lane, wrapping.
	[[nodiscard]] [[gnu::always_inline]] friend U32Pack operator-(U32Pack a, U32Pack b) {
		return U32Pack{a.v.Subtract(b.v)};
	}
	/// @brief Lanewise bitwise or.
	[[nodiscard]] [[gnu::always_inline]] friend U32Pack operator|(U32Pack a, U32Pack b) {
		return U32Pack{a.v.BitwiseOr(b.v)};
	}
	/// @brief Lanewise bitwise exclusive or.
	[[nodiscard]] [[gnu::always_inline]] friend U32Pack operator^(U32Pack a, U32Pack b) {
		return U32Pack{a.v.BitwiseXor(b.v)};
	}
	/// @brief The low 32 bits of @p a · @p b in each lane (vmul.i32: half rate on the A9).
	[[nodiscard]] [[gnu::always_inline]] friend U32Pack operator*(U32Pack a, U32Pack b) {
		return U32Pack{a.v.Multiply(b.v)};
	}
	/// @brief Each lane shifted left by @p shift, in [0, 32).
	[[nodiscard]] [[gnu::always_inline]] friend U32Pack operator<<(U32Pack a, int shift) {
		return U32Pack{a.v.ShiftLeft(shift)};
	}
	/// @brief Each lane shifted right (logical) by @p shift, in [0, 32).
	[[nodiscard]] [[gnu::always_inline]] friend U32Pack operator>>(U32Pack a, int shift) {
		return U32Pack{a.v.ShiftRight(shift)};
	}
	/// @brief Each lane of @p a shifted right (logical) by the same lane of @p counts (each below 32).
	[[nodiscard]] [[gnu::always_inline]] friend U32Pack operator>>(U32Pack a, U32Pack counts) {
		return U32Pack{a.v.ShiftRight(counts.v.template As<int32_t>())};
	}
	/// @brief Each lane of @p a shifted left by the same lane of @p counts (each below 32).
	[[nodiscard]] [[gnu::always_inline]] friend U32Pack operator<<(U32Pack a, U32Pack counts) {
		return U32Pack{a.v.ShiftLeft(counts.v.template As<int32_t>())};
	}
	/// @brief Each lane's unsigned @p a < @p b, as a Mask that Pack<f32, N>'s select also reads.
	[[nodiscard]] [[gnu::always_inline]] friend Mask<N> operator<(U32Pack a, U32Pack b) {
		return {a.v.LessThan(b.v).ToMask()};
	}
	/// @brief @p a where @p m holds, @p b elsewhere: a bitwise blend, the mask's lanes all ones or all zeros.
	[[nodiscard]] [[gnu::always_inline]] friend U32Pack select(Mask<N> m, U32Pack a, U32Pack b) {
		// A predicate's Select (vbsl), as Pack's select.
		return U32Pack{argon::Predicate<typename Vector::vector_type>::FromMask(m.bits).Select(a.v, b.v)};
	}
	/// @brief Lane i is `base[index.get(i)]`: N scalar loads (NEON has no gather).
	/// @pre Every index is inside the table (the caller's bound).
	[[nodiscard]] [[gnu::always_inline]] friend Pack<f32, N> gather_at(const f32* base, U32Pack index) {
		std::array<f32, N> out;
		for (std::size_t i = 0; i < N; ++i) {
			out[i] = base[index.get(i)];
		}
		return Pack<f32, N>::load(out.data());
	}
};

/// @brief @p x's lanes' bits, unchanged.
template <std::size_t N>
[[nodiscard]] [[gnu::always_inline]] inline U32Pack<N> bits(Pack<f32, N> x) {
	return U32Pack<N>{x.v.template As<uint32_t>()};
}
/// @brief The floats whose bits @p x's lanes are.
template <std::size_t N>
[[nodiscard]] [[gnu::always_inline]] inline Pack<f32, N> from_bits(U32Pack<N> x) {
	return Pack<f32, N>{x.v.template As<float>()};
}
/// @brief Each lane of @p x truncated toward zero to an int32, as its bits.
/// @pre Each lane is within int32's range.
template <std::size_t N>
[[nodiscard]] [[gnu::always_inline]] inline U32Pack<N> to_int_bits(Pack<f32, N> x) {
	auto whole = x.v.template ConvertTo<int32_t>();
	return U32Pack<N>{whole.template As<uint32_t>()};
}
/// @brief Each lane of @p x read as an int32 and converted to the nearest float.
template <std::size_t N>
[[nodiscard]] [[gnu::always_inline]] inline Pack<f32, N> from_int_bits(U32Pack<N> x) {
	auto ints = x.v.template As<int32_t>();
	return Pack<f32, N>{ints.template ConvertTo<float>()};
}

} // namespace deluge::dsp

namespace deluge::dsp::detail {
template <class V>
struct U32For;
template <>
struct U32For<f32> {
	using type = uint32_t;
};
template <std::size_t N>
struct U32For<Pack<f32, N>> {
	using type = U32Pack<N>;
};
} // namespace deluge::dsp::detail

export namespace deluge::dsp {

/// @brief The phase type that goes with signal type @p V: uint32_t for f32, U32Pack<N> for Pack<f32, N>.
template <class V>
using U32Of = detail::U32For<V>::type;

/// @brief The lanes in @p V: 1 for f32, N for Pack<f32, N>.
template <class V>
inline constexpr std::size_t kLanesOf = 1;
/// @brief The lanes in @p V: 1 for f32, N for Pack<f32, N>.
template <std::size_t N>
inline constexpr std::size_t kLanesOf<Pack<f32, N>> = N;

/// @brief The largest |cycles| @ref phase_of takes; larger values clamp to it.
/// @details 127 · 2^24 fits an int32, so the convert never saturates and x86 and NEON agree.
inline constexpr f32 kPhaseOfLimit = 127.f;

/// @brief @p phase as cycles in [0, 1), exact: its top 24 bits over 2^24.
[[nodiscard]] [[gnu::always_inline]] inline f32 to_unit(uint32_t phase) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	return static_cast<f32>(phase >> 8) * 0x1p-24f;
}

/// @brief Each lane of @p phase as cycles in [0, 1), exact, as the scalar @ref to_unit.
template <std::size_t N>
[[nodiscard]] [[gnu::always_inline]] inline Pack<f32, N> to_unit(U32Pack<N> phase) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	auto top = (phase >> 8).v;
	const Pack<f32, N> whole{top.template ConvertTo<float>()};
	return whole * Pack<f32, N>{0x1p-24f};
}

/// @brief A phase difference @p d as signed cycles in [−0.5, 0.5), to 2^−24 of a cycle: the shorter way round.
[[nodiscard]] [[gnu::always_inline]] inline f32 to_signed_unit(uint32_t d) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	return static_cast<f32>(static_cast<int32_t>(d) >> 8) * 0x1p-24f;
}
/// @brief Each lane of @p d as signed cycles, as the scalar @ref to_signed_unit.
template <std::size_t N>
[[nodiscard]] [[gnu::always_inline]] inline Pack<f32, N> to_signed_unit(U32Pack<N> d) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	auto ints = d.v.template As<int32_t>().ShiftRight(8);
	return Pack<f32, N>{ints.template ConvertTo<float>()} * Pack<f32, N>{0x1p-24f};
}

/// @brief @p cycles (signed) as a wrapped phase, to 2^−24 of a cycle (truncated toward zero).
/// @pre @p cycles is finite; beyond ±@ref kPhaseOfLimit it clamps.
[[nodiscard]] [[gnu::always_inline]] inline uint32_t phase_of(f32 cycles) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const f32 c = std::clamp(cycles, -kPhaseOfLimit, kPhaseOfLimit);
	return static_cast<uint32_t>(static_cast<int32_t>(c * 16777216.f)) << 8;
}

/// @brief Each lane of @p cycles as a wrapped phase, as the scalar @ref phase_of.
template <std::size_t N>
[[nodiscard]] [[gnu::always_inline]] inline U32Pack<N> phase_of(Pack<f32, N> cycles) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const Pack<f32, N> c = min(max(cycles, Pack<f32, N>{-kPhaseOfLimit}), Pack<f32, N>{kPhaseOfLimit});
	const Pack<f32, N> scaled = c * Pack<f32, N>{16777216.f};
	return to_int_bits(scaled) << 8;
}

/// @brief @p x truncated toward zero, as a uint32_t.
/// @pre @p x is in [0, 2^32).
[[nodiscard]] [[gnu::always_inline]] inline uint32_t truncate_to_u32(f32 x) {
	return static_cast<uint32_t>(x);
}
/// @brief Each lane of @p x truncated toward zero, as the scalar @ref truncate_to_u32.
template <std::size_t N>
[[nodiscard]] [[gnu::always_inline]] inline U32Pack<N> truncate_to_u32(Pack<f32, N> x) {
	auto whole = x.v.template ConvertTo<uint32_t>();
	return U32Pack<N>{whole};
}

/// @brief @p cycles per sample as a phase increment, to full 32-bit precision: cycles · 2^32 is exact in float (a power
/// of two), so its truncation is the exact increment's. For a block's values, not a step.
/// @pre @p cycles is in [0, 1) in each lane.
template <class V>
[[nodiscard]] inline U32Of<V> increment_of(V cycles) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	if constexpr (std::same_as<V, f32>) {
		deluge::contract::audit(cycles >= 0.f && cycles < 1.f);
	}
	return truncate_to_u32(cycles * V{4294967296.f});
}

/// @brief @p base[@p index]: the scalar form of a U32Pack's gather_at.
/// @pre @p index is inside the table (the caller's bound).
[[nodiscard]] [[gnu::always_inline]] inline f32 gather_at(const f32* base, uint32_t index) {
	return base[index];
}

/// @brief Lane @p l of @p v; for a scalar, @p l is 0.
[[nodiscard, gnu::always_inline]] inline f32 lane_of(f32 v, std::size_t /*l*/) {
	return v;
}
/// @brief Lane @p l of @p v.
template <std::size_t N>
[[nodiscard, gnu::always_inline]] inline f32 lane_of(const Pack<f32, N>& v, std::size_t l) {
	return v.get(l);
}
/// @brief Lane @p l of @p v; for a scalar, @p l is 0.
[[nodiscard, gnu::always_inline]] inline uint32_t lane_of(uint32_t v, std::size_t /*l*/) {
	return v;
}
/// @brief Lane @p l of @p v.
template <std::size_t N>
[[nodiscard, gnu::always_inline]] inline uint32_t lane_of(const U32Pack<N>& v, std::size_t l) {
	return v.get(l);
}

/// @brief Sets lane @p lane of @p v to @p x; for a scalar, @p lane is 0.
inline void put_lane(f32& v, [[maybe_unused]] std::size_t lane, f32 x) {
	deluge::contract::audit(lane == 0);
	v = x;
}
/// @brief Sets lane @p lane of @p v to @p x.
template <std::size_t N>
void put_lane(Pack<f32, N>& v, std::size_t lane, f32 x) {
	v.set(lane, x);
}
/// @brief Sets lane @p lane of @p v to @p x; for a scalar, @p lane is 0.
inline void put_lane(uint32_t& v, [[maybe_unused]] std::size_t lane, uint32_t x) {
	deluge::contract::audit(lane == 0);
	v = x;
}
/// @brief Sets lane @p lane of @p v to @p x.
template <std::size_t N>
void put_lane(U32Pack<N>& v, std::size_t lane, uint32_t x) {
	v.set(lane, x);
}

} // namespace deluge::dsp
