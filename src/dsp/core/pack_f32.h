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

#include "dsp/core/pack.h"
#include "dsp/core/recip_estimate.h"
#include "dsp/core/sample.h"

#include <array>
#include <bit>
#include <cassert>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>

#ifdef __ARM_NEON
#include <arm_neon.h>
#endif

/// @file
/// @brief Pack<f32, 2> and Pack<f32, 4> on a NEON d or q register, and mul_add, fused where the target can.
///
/// **The scalar and the pack round alike.** Every float operation here, scalar or packed, is written in this file's
/// own function bodies, each opening with `#pragma clang fp contract(off) reassociate(off) reciprocal(off)`. Clang
/// fixes an instruction's float semantics in the function body that contains it, and inlining keeps them, so these
/// operations neither fuse, reorder nor take a reciprocal, whatever float flags the including file is built with (the
/// device's `-funsafe-math-optimizations` among them). That is why the pack's lanes are a GNU vector
/// (@ref detail::F32Lanes) whose `+`, `−` and `*` are written here: Argon's and arm_neon.h's operations, and SIMDe's on
/// a host, are bodies in their own headers, compiled under the including file's flags. On a NEON target the vector
/// operations are the NEON instructions. The fused @ref mul_add is the exact `fma` in either form.
///
/// The one flag the pragma cannot clear is no-signed-zeros (`#pragma float_control(precise, on)`, which would, is
/// ignored on 32-bit ARM). It licenses only rewrites that treat a zero's sign as insignificant, and the operations here
/// (+, −, ·, the comparisons, select; no division) carry a zero's sign into nothing but other zeros, so at worst a lane
/// and its scalar reference could differ in the sign of a zero; the unsafe-math specs
/// (tests/unit/dsp/unsafe_math/*_unsafe_math_spec.cpp) hold them bit for bit under the device's flags.
///
/// A lane of a pack's result is then bit for bit the scalar result under flush-to-zero (fp::FlushToZero), which ARMv7
/// NEON always applies. The scalar overloads here (mul_add, abs, sum) complete the set so that a kernel step written
/// over V compiles for f32. The pragmas are clang's: a compiler without them would contract by default.
namespace deluge::dsp {

namespace detail {
/// Whether the target has a fused float multiply-add instruction.
[[nodiscard]] consteval bool has_fused_mul_add() {
#if defined(__ARM_FEATURE_FMA) || defined(__FMA__)
	return true;
#else
	return false;
#endif
}
} // namespace detail

/// @brief Whether this target has a fused float multiply-add, which @ref mul_add then uses: AArch64, ARMv7 with VFPv4,
/// x86 with FMA. False on the Cortex-A9.
inline constexpr bool kFusedMulAdd = detail::has_fused_mul_add();

/// @brief @p a + @p b · @p c: one rounding where @ref kFusedMulAdd, two where not.
[[nodiscard]] [[gnu::always_inline]] inline f32 mul_add(f32 a, f32 b, f32 c) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	if constexpr (kFusedMulAdd) {
		return std::fma(b, c, a);
	}
	else {
		return a + (b * c);
	}
}

/// @brief |@p x|: the scalar form of a pack's abs, which a step written over V calls.
/// @note Inside namespace deluge::dsp this hides the global integer ::abs for unqualified calls; an integer absolute
/// value there is std::abs.
[[nodiscard]] [[gnu::always_inline]] inline f32 abs(f32 x) {
	return std::fabs(x);
}

/// @brief @p x: the scalar form of a pack's lane sum, a one-lane pack's only lane.
[[nodiscard]] [[gnu::always_inline]] inline f32 sum(f32 x) {
	return x;
}

/// @brief The integer part of @p x, which must be in [0, 2^23): the scalar form of a pack's trunc_nonnegative, which a
/// step written over V calls. It equals ⌊x⌋ there, and is a float-to-int-to-float round trip rather than a library
/// call.
[[nodiscard]] [[gnu::always_inline]] inline f32 trunc_nonnegative(f32 x) {
	assert(x >= 0.f && x < 8388608.f);
	return static_cast<f32>(static_cast<int32_t>(x));
}

/// @brief @p base[@p index]: the scalar form of a pack's gather.
/// @pre @p index is a non-negative integer held in an f32 and inside the table (asserted in debug builds up to
/// non-negativity and integrality; the upper bound is the caller's).
[[nodiscard]] [[gnu::always_inline]] inline f32 gather(const f32* base, f32 index) {
	assert(index >= 0.f && index == std::floor(index));
	return base[static_cast<std::size_t>(index)];
}

/// @brief 1/@p x as NEON takes it: the hardware estimate (VRECPE) refined by two Newton steps (VRECPS), e ← e·(2 −
/// x·e).
/// @details Within 2 ulp of 1/x for normal |x| below 2^125; ±0 gives ±inf, ±inf and |x| ≥ 2^126 give ±0, NaN the
/// default NaN. On NEON the instructions themselves, on one lane; elsewhere @ref recip_estimate and @ref recip_step,
/// their exact emulations, so a host, the device and every lane of a pack take the same reciprocal. Pack<f32, N> has no
/// division, so a kernel written over V divides with this.
[[nodiscard]] [[gnu::always_inline]] inline f32 reciprocal(f32 x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
#ifdef __ARM_NEON
	const float32x2_t v = vdup_n_f32(x);
	float32x2_t e = vrecpe_f32(v);
	e = vmul_f32(e, vrecps_f32(v, e));
	e = vmul_f32(e, vrecps_f32(v, e));
	return vget_lane_f32(e, 0);
#else
	f32 e = recip_estimate(x);
	e = e * recip_step(x, e);
	e = e * recip_step(x, e);
	return e;
#endif
}

/// @brief 1/√@p x as NEON takes it: the hardware estimate (VRSQRTE) refined by two Newton steps (VRSQRTS),
/// e ← e·(3 − x·e·e)/2.
/// @details Within 3 ulp of 1/√x for normal positive x in [2^−60, 2^60]; ±0 gives ±inf, +inf gives +0, negative x and
/// NaN the default NaN. On NEON the instructions themselves, on one lane; elsewhere @ref rsqrt_estimate and @ref
/// rsqrt_step, their exact emulations, so a host, the device and every lane of a pack take the same value.
[[nodiscard]] [[gnu::always_inline]] inline f32 rsqrt(f32 x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
#ifdef __ARM_NEON
	const float32x2_t v = vdup_n_f32(x);
	float32x2_t e = vrsqrte_f32(v);
	e = vmul_f32(e, vrsqrts_f32(vmul_f32(v, e), e));
	e = vmul_f32(e, vrsqrts_f32(vmul_f32(v, e), e));
	return vget_lane_f32(e, 0);
#else
	f32 e = rsqrt_estimate(x);
	e = e * rsqrt_step(x * e, e);
	e = e * rsqrt_step(x * e, e);
	return e;
#endif
}

/// @brief Stores @p value at @p base[@p index]: the scalar form of a pack's scatter.
/// @pre As @ref gather's.
[[gnu::always_inline]] inline void scatter(f32* base, f32 index, f32 value) {
	assert(index >= 0.f && index == std::floor(index));
	base[static_cast<std::size_t>(index)] = value;
}

/// @brief @p x: the scalar form of a pack's largest lane.
[[nodiscard]] [[gnu::always_inline]] inline f32 max_lane(f32 x) {
	assert(!std::isnan(x));
	return x;
}

/// @brief @p x: the scalar form of a mask's any.
[[nodiscard]] [[gnu::always_inline]] inline bool any(bool x) {
	return x;
}

namespace detail {
/// N f32 lanes as a GNU vector: a q register for 4, a d register for 2.
template <std::size_t N>
using F32Lanes = f32 __attribute__((vector_size(N * sizeof(f32))));
/// The same lanes' bits.
template <std::size_t N>
using U32Lanes = uint32_t __attribute__((vector_size(N * sizeof(uint32_t))));
/// N int32 lanes, the same width as F32Lanes<N>.
template <std::size_t N>
using I32Lanes = int32_t __attribute__((vector_size(N * sizeof(int32_t))));
} // namespace detail

/// @brief The per-lane result of a comparison of two Pack<f32, N>, which @ref select reads.
template <std::size_t N>
requires(N == 2 || N == 4)
struct Mask {
	/// All ones in a lane where the comparison held, zero elsewhere: the vector comparison's own result type.
	decltype(detail::F32Lanes<N>{} < detail::F32Lanes<N>{}) bits;

	/// @brief Whether the comparison held in lane @p i. No float arithmetic: a read of the lane's bits.
	[[nodiscard]] [[gnu::always_inline]] bool get(std::size_t i) const { return bits[i] != 0; }

	/// @brief The lanes where both @p a and @p b hold. No float arithmetic: an AND of the lanes' bits.
	[[nodiscard]] [[gnu::always_inline]] friend Mask operator&(Mask a, Mask b) { return {a.bits & b.bits}; }

	/// @brief The lanes where either @p a or @p b holds. No float arithmetic: an OR of the lanes' bits.
	[[nodiscard]] [[gnu::always_inline]] friend Mask operator|(Mask a, Mask b) { return {a.bits | b.bits}; }
};

/// @brief N f32 lanes on one NEON register.
/// @details min and max are `a > b ? b : a` and `a < b ? b : a`, as the scalar ones, not the hardware's, which differ
/// at equal operands (±0) and NaN.
template <std::size_t N>
requires(N == 2 || N == 4)
struct Pack<f32, N> {
	using Lanes = detail::F32Lanes<N>; ///< The vector.
	Lanes v;                           ///< The lanes.

	Pack() = default;
	/// @brief @p x in every lane, as Pack<T, N>'s converting constructor: a scalar operand broadcasts.
	template <std::same_as<f32> U>
	// A scalar converts implicitly, so that one expression compiles for a scalar and for a pack.
	// NOLINTNEXTLINE(google-explicit-constructor,cppcoreguidelines-explicit-constructor,hicpp-explicit-conversions)
	[[gnu::always_inline]] Pack(U x) {
		for (std::size_t i = 0; i < N; ++i) {
			v[i] = x;
		}
	}
	/// @brief The lanes of @p x.
	[[gnu::always_inline]] explicit Pack(Lanes x) : v{x} {}

	[[nodiscard]] [[gnu::always_inline]] static Pack broadcast(f32 x) { return Pack{x}; }
	/// @brief Lanes 0 … N−1 from @p p[0] … @p p[N−1].
	[[nodiscard]] [[gnu::always_inline]] static Pack load(const f32* p) {
		Pack r;
		std::memcpy(&r.v, p, sizeof(Lanes));
		return r;
	}
	/// @brief Lanes 0 … N−1 to @p p[0] … @p p[N−1].
	[[gnu::always_inline]] void store(f32* p) const { std::memcpy(p, &v, sizeof(Lanes)); }
	/// @brief Lane @p i.
	[[nodiscard]] [[gnu::always_inline]] f32 get(std::size_t i) const { return v[i]; }
	/// @brief Sets lane @p i to @p x.
	[[gnu::always_inline]] void set(std::size_t i, f32 x) { v[i] = x; }

	[[nodiscard]] [[gnu::always_inline]] friend Pack operator+(Pack a, Pack b) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		return Pack{a.v + b.v};
	}
	[[nodiscard]] [[gnu::always_inline]] friend Pack operator-(Pack a, Pack b) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		return Pack{a.v - b.v};
	}
	[[nodiscard]] [[gnu::always_inline]] friend Pack operator*(Pack a, Pack b) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		return Pack{a.v * b.v};
	}
	/// @brief @p a + @p b · @p c in each lane, as the scalar @ref mul_add.
	[[nodiscard]] [[gnu::always_inline]] friend Pack mul_add(Pack a, Pack b, Pack c) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		if constexpr (kFusedMulAdd) {
			return Pack{__builtin_elementwise_fma(b.v, c.v, a.v)};
		}
		else {
			return Pack{a.v + (b.v * c.v)};
		}
	}
	[[nodiscard]] [[gnu::always_inline]] friend Pack min(Pack a, Pack b) { return select(a > b, b, a); }
	[[nodiscard]] [[gnu::always_inline]] friend Pack max(Pack a, Pack b) { return select(a < b, b, a); }
	/// @brief |@p a|: the sign bit cleared, as std::fabs and vabs do.
	[[nodiscard]] [[gnu::always_inline]] friend Pack abs(Pack a) {
		using Bits = detail::U32Lanes<N>;
		return Pack{std::bit_cast<Lanes>(std::bit_cast<Bits>(a.v) & 0x7fffffffU)};
	}
	[[nodiscard]] [[gnu::always_inline]] friend Mask<N> operator<(Pack a, Pack b) { return {a.v < b.v}; }
	[[nodiscard]] [[gnu::always_inline]] friend Mask<N> operator>(Pack a, Pack b) { return {a.v > b.v}; }
	[[nodiscard]] [[gnu::always_inline]] friend Mask<N> operator<=(Pack a, Pack b) { return {a.v <= b.v}; }
	[[nodiscard]] [[gnu::always_inline]] friend Mask<N> operator>=(Pack a, Pack b) { return {a.v >= b.v}; }
	/// @brief The integer part of each lane of @p a, which must be in [0, 2^23): ⌊a⌋ there. Exact: a convert to int32
	/// and back, so the Cortex-A9 (no vrndm) needs no per-lane library call.
	[[nodiscard]] [[gnu::always_inline]] friend Pack trunc_nonnegative(Pack a) {
		using Ints = detail::I32Lanes<N>;
		for (std::size_t i = 0; i < N; ++i) {
			assert(a.v[i] >= 0.f && a.v[i] < 8388608.f);
		}
		return Pack{__builtin_convertvector(__builtin_convertvector(a.v, Ints), Lanes)};
	}
	/// @brief @p a where @p m holds, @p b elsewhere.
	[[nodiscard]] [[gnu::always_inline]] friend Pack select(Mask<N> m, Pack a, Pack b) {
		return Pack{m.bits ? a.v : b.v};
	}
	/// @brief Lane i is `base[index.get(i)]`. No float arithmetic: N scalar loads.
	/// @pre Every index is a non-negative integer held in f32 and inside the table (asserted in debug builds up to
	/// non-negativity and integrality; the upper bound is the caller's).
	[[nodiscard]] [[gnu::always_inline]] friend Pack gather(const f32* base, Pack index) {
		std::array<f32, N> out;
		for (std::size_t i = 0; i < N; ++i) {
			assert(index.v[i] >= 0.f && index.v[i] == std::floor(index.v[i]));
			out[i] = base[static_cast<std::size_t>(index.v[i])];
		}
		return load(out.data());
	}
	/// @brief Lane i is stored to `base[index.get(i)]`, lane 0 first. No float arithmetic: N scalar stores, so where
	/// two lanes share an index the higher lane's value is the one left.
	/// @pre As @ref gather's.
	[[gnu::always_inline]] friend void scatter(f32* base, Pack index, Pack value) {
		for (std::size_t i = 0; i < N; ++i) {
			assert(index.v[i] >= 0.f && index.v[i] == std::floor(index.v[i]));
			base[static_cast<std::size_t>(index.v[i])] = value.v[i];
		}
	}
	/// @brief The largest lane, as a chain of the scalar max from lane 0. No rounding; NaN-free lanes assumed
	/// (asserted).
	[[nodiscard]] [[gnu::always_inline]] friend f32 max_lane(Pack a) {
		f32 m = a.v[0];
		for (std::size_t i = 0; i < N; ++i) {
			assert(!std::isnan(a.v[i]));
			m = m < a.v[i] ? a.v[i] : m;
		}
		return m;
	}
	/// @brief Each lane's reciprocal, as the scalar @ref reciprocal takes it: VRECPE and two VRECPS steps on NEON,
	/// their emulation lane by lane elsewhere.
	[[nodiscard]] [[gnu::always_inline]] friend Pack reciprocal(Pack x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
#ifdef __ARM_NEON
		if constexpr (N == 4) {
			const auto in = std::bit_cast<float32x4_t>(x.v);
			float32x4_t e = vrecpeq_f32(in);
			e = vmulq_f32(e, vrecpsq_f32(in, e));
			e = vmulq_f32(e, vrecpsq_f32(in, e));
			return Pack{std::bit_cast<Lanes>(e)};
		}
		else {
			const auto in = std::bit_cast<float32x2_t>(x.v);
			float32x2_t e = vrecpe_f32(in);
			e = vmul_f32(e, vrecps_f32(in, e));
			e = vmul_f32(e, vrecps_f32(in, e));
			return Pack{std::bit_cast<Lanes>(e)};
		}
#else
		Pack e;
		for (std::size_t i = 0; i < N; ++i) {
			e.v[i] = recip_estimate(x.v[i]);
		}
		for (int round = 0; round < 2; ++round) {
			Pack step;
			for (std::size_t i = 0; i < N; ++i) {
				step.v[i] = recip_step(x.v[i], e.v[i]);
			}
			e = e * step;
		}
		return e;
#endif
	}
	/// @brief Each lane's reciprocal square root, as the scalar @ref rsqrt takes it: VRSQRTE and two VRSQRTS steps on
	/// NEON, their emulation lane by lane elsewhere.
	[[nodiscard]] [[gnu::always_inline]] friend Pack rsqrt(Pack x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
#ifdef __ARM_NEON
		if constexpr (N == 4) {
			const auto in = std::bit_cast<float32x4_t>(x.v);
			float32x4_t e = vrsqrteq_f32(in);
			e = vmulq_f32(e, vrsqrtsq_f32(vmulq_f32(in, e), e));
			e = vmulq_f32(e, vrsqrtsq_f32(vmulq_f32(in, e), e));
			return Pack{std::bit_cast<Lanes>(e)};
		}
		else {
			const auto in = std::bit_cast<float32x2_t>(x.v);
			float32x2_t e = vrsqrte_f32(in);
			e = vmul_f32(e, vrsqrts_f32(vmul_f32(in, e), e));
			e = vmul_f32(e, vrsqrts_f32(vmul_f32(in, e), e));
			return Pack{std::bit_cast<Lanes>(e)};
		}
#else
		Pack e;
		for (std::size_t i = 0; i < N; ++i) {
			e.v[i] = rsqrt_estimate(x.v[i]);
		}
		for (int round = 0; round < 2; ++round) {
			const Pack xe = x * e;
			Pack step;
			for (std::size_t i = 0; i < N; ++i) {
				step.v[i] = rsqrt_step(xe.v[i], e.v[i]);
			}
			e = e * step;
		}
		return e;
#endif
	}
	/// @brief The lanes' sum, lane 0 first, then each next lane added in order.
	[[nodiscard]] [[gnu::always_inline]] friend f32 sum(Pack a) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		f32 s = a.v[0];
		for (std::size_t i = 1; i < N; ++i) {
			s = s + a.v[i];
		}
		return s;
	}
};

/// @brief The lanes' indices as floats: Pack{0, 1, …, N−1}, or 0 for a scalar's one lane. A kernel written over V
/// locates its lane's share of owner-held memory with it.
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline V lane_index() {
	if constexpr (std::same_as<V, f32>) {
		return 0.f;
	}
	else {
		V r;
		for (std::size_t i = 0; i < sizeof(typename V::Lanes) / sizeof(f32); ++i) {
			r.set(i, static_cast<f32>(i));
		}
		return r;
	}
}

/// @brief Whether any lane of @p m holds. No float arithmetic: an OR of the lanes' bits.
/// @details On NEON the lanes reduce in the vector domain (a pairwise maximum of the unsigned lanes) so that one lane
/// crosses to the core; compilers otherwise turn the OR into a per-lane bit gather, and reading a lane costs a transfer
/// on the A9.
template <std::size_t N>
[[nodiscard]] [[gnu::always_inline]] inline bool any(Mask<N> m) {
#ifdef __ARM_NEON
	if constexpr (N == 4) {
		const uint32x4_t u = vreinterpretq_u32_s32(m.bits);
#ifdef __aarch64__
		return vmaxvq_u32(u) != 0;
#else
		const uint32x2_t halves = vorr_u32(vget_low_u32(u), vget_high_u32(u));
		return vget_lane_u32(vpmax_u32(halves, halves), 0) != 0;
#endif
	}
	else {
		const uint32x2_t u = vreinterpret_u32_s32(m.bits);
#ifdef __aarch64__
		return vmaxv_u32(u) != 0;
#else
		return vget_lane_u32(vpmax_u32(u, u), 0) != 0;
#endif
	}
#else
	if constexpr (N == 4) {
		const auto halves =
		    __builtin_shufflevector(m.bits, m.bits, 0, 1) | __builtin_shufflevector(m.bits, m.bits, 2, 3);
		return (halves | __builtin_shufflevector(halves, halves, 1, 0))[0] != 0;
	}
	else {
		return (m.bits | __builtin_shufflevector(m.bits, m.bits, 1, 0))[0] != 0;
	}
#endif
}

/// @brief Transposes @p m in place: lane c of row r becomes lane r of row c.
template <std::size_t N>
[[gnu::always_inline]] inline void transpose(std::array<Pack<f32, N>, N>& m) {
	using P = Pack<f32, N>;
	if constexpr (N == 2) {
		const auto r0 = __builtin_shufflevector(m[0].v, m[1].v, 0, 2);
		const auto r1 = __builtin_shufflevector(m[0].v, m[1].v, 1, 3);
		m[0] = P{r0};
		m[1] = P{r1};
	}
	else {
		// Rows a, b, c, d: transpose each 2×2 block of a with b and of c with d (vtrn), then pair the blocks' halves.
		const auto ab_even = __builtin_shufflevector(m[0].v, m[1].v, 0, 4, 2, 6); // a0 b0 a2 b2
		const auto ab_odd = __builtin_shufflevector(m[0].v, m[1].v, 1, 5, 3, 7);  // a1 b1 a3 b3
		const auto cd_even = __builtin_shufflevector(m[2].v, m[3].v, 0, 4, 2, 6); // c0 d0 c2 d2
		const auto cd_odd = __builtin_shufflevector(m[2].v, m[3].v, 1, 5, 3, 7);  // c1 d1 c3 d3
		m[0] = P{__builtin_shufflevector(ab_even, cd_even, 0, 1, 4, 5)};
		m[1] = P{__builtin_shufflevector(ab_odd, cd_odd, 0, 1, 4, 5)};
		m[2] = P{__builtin_shufflevector(ab_even, cd_even, 2, 3, 6, 7)};
		m[3] = P{__builtin_shufflevector(ab_odd, cd_odd, 2, 3, 6, 7)};
	}
}

/// @brief @p x clamped to [@p lo, @p hi] in each lane of V (f32 or Pack<f32, N>), as std::clamp: a NaN passes through.
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline V clamp_lanes(V x, f32 lo, f32 hi) {
	return select(x < V{lo}, V{lo}, select(V{hi} < x, V{hi}, x));
}

/// @brief Each lane of @p x that is not NaN, else @p otherwise.
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline V or_if_nan(V x, f32 otherwise) {
	return select(x >= V{-std::numeric_limits<f32>::infinity()}, x, V{otherwise});
}

} // namespace deluge::dsp
