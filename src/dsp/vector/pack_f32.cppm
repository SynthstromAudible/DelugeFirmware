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
/// @brief Pack<f32, 2> and Pack<f32, 4> on a NEON d or q register, as Argon's vectors, and mul_add, fused where the
/// target can.
///
/// **The scalar and the pack round alike.** Clang fixes an instruction's float semantics in the function body that
/// contains it, and inlining keeps them. The pack's arithmetic is Argon's, whose float operator bodies open with
/// `#pragma clang fp contract(off) reassociate(off) reciprocal(off)` (ARGON_STRICT_FLOAT), and the scalar operations
/// here open with the same pragma, so neither fuses, reorders nor takes a reciprocal, whatever float flags the
/// including file is built with (a `-funsafe-math-optimizations` build's among them). On a NEON target Argon's
/// operations are the NEON instructions; on a host, SIMDe's. The fused @ref mul_add is the exact `fma` in either form.
///
/// The one flag the pragma cannot clear is no-signed-zeros (`#pragma float_control(precise, on)`, which would, is
/// ignored on 32-bit ARM). It licenses only rewrites that treat a zero's sign as insignificant, and the operations here
/// (+, −, ·, the comparisons, select; no division) carry a zero's sign into nothing but other zeros, so at worst a lane
/// and its scalar reference could differ in the sign of a zero; the unsafe-math specs
/// (tests/unit/dsp/unsafe_math/*_unsafe_math_spec.cpp) hold them bit for bit under those flags.
///
/// A lane of a pack's result is then bit for bit the scalar result under flush-to-zero (fp::FlushToZero), which ARMv7
/// NEON always applies. The scalar overloads here (mul_add, abs, sum) complete the set so that a kernel step written
/// over V compiles for f32. The pragmas are clang's: a compiler without them would contract by default.
export module deluge.dsp.vector:pack_f32;

import std.compat;
import argon;
import deluge.dsp.core;
import deluge.base.contract;
import :recip_estimate;

namespace deluge::dsp::detail {
/// Whether the target has a fused float multiply-add instruction.
[[nodiscard]] consteval bool has_fused_mul_add() {
#if defined(__ARM_FEATURE_FMA) || defined(__FMA__)
	return true;
#else
	return false;
#endif
}
} // namespace deluge::dsp::detail

export namespace deluge::dsp {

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
	deluge::contract::audit(x >= 0.f && x < 8388608.f);
	return static_cast<f32>(static_cast<int32_t>(x));
}

/// @brief @p base[@p index]: the scalar form of a pack's gather.
/// @pre @p index is a non-negative integer held in an f32 and inside the table (audited up to
/// non-negativity and integrality; the upper bound is the caller's).
[[nodiscard]] [[gnu::always_inline]] inline f32 gather(const f32* base, f32 index) {
	deluge::contract::audit(index >= 0.f && index == std::floor(index));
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
	const ArgonHalf<float> v{x};
	ArgonHalf<float> e = v.ReciprocalEstimate();
	e = e.Multiply(v.ReciprocalStep(e));
	e = e.Multiply(v.ReciprocalStep(e));
	return e.GetLane(0).Get();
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
	const ArgonHalf<float> v{x};
	ArgonHalf<float> e = v.ReciprocalSqrtEstimate();
	e = e.Multiply(v.Multiply(e).ReciprocalSqrtStep(e));
	e = e.Multiply(v.Multiply(e).ReciprocalSqrtStep(e));
	return e.GetLane(0).Get();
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
	deluge::contract::audit(index >= 0.f && index == std::floor(index));
	base[static_cast<std::size_t>(index)] = value;
}

/// @brief @p x: the scalar form of a pack's largest lane.
[[nodiscard]] [[gnu::always_inline]] inline f32 max_lane(f32 x) {
	deluge::contract::audit(!std::isnan(x));
	return x;
}

/// @brief @p x: the scalar form of a mask's any.
[[nodiscard]] [[gnu::always_inline]] inline bool any(bool x) {
	return x;
}

} // namespace deluge::dsp

namespace deluge::dsp::detail {
/// The Argon vector of N lanes of @p T: a q register's Argon<T> for 4 32-bit lanes, a d register's ArgonHalf<T> for 2.
template <class T, std::size_t N>
struct ArgonOf;
template <class T>
struct ArgonOf<T, 4> {
	using type = Argon<T>;
};
template <class T>
struct ArgonOf<T, 2> {
	using type = ArgonHalf<T>;
};
/// N f32 lanes as Argon's vector.
template <std::size_t N>
using ArgonF32 = ArgonOf<float, N>::type;
/// N i32 lanes as Argon's vector.
template <std::size_t N>
using ArgonI32 = ArgonOf<int32_t, N>::type;
} // namespace deluge::dsp::detail

export namespace deluge::dsp {

/// N u32 lanes as Argon's vector: a mask's lanes, and U32Pack's.
template <std::size_t N>
using ArgonU32 = detail::ArgonOf<uint32_t, N>::type;

/// @brief The per-lane result of a comparison of two Pack<f32, N>, which @ref select reads.
template <std::size_t N>
requires(N == 2 || N == 4)
struct Mask {
	/// All ones in a lane where the comparison held, zero elsewhere.
	ArgonU32<N> bits;

	/// @brief Whether the comparison held in lane @p i. No float arithmetic: a read of the lane's bits.
	[[nodiscard]] [[gnu::always_inline]] bool get(std::size_t i) const { return bits.GetLane(i).Get() != 0; }

	/// @brief The lanes where both @p a and @p b hold. No float arithmetic: an AND of the lanes' bits.
	[[nodiscard]] [[gnu::always_inline]] friend Mask operator&(Mask a, Mask b) { return {a.bits.BitwiseAnd(b.bits)}; }

	/// @brief The lanes where either @p a or @p b holds. No float arithmetic: an OR of the lanes' bits.
	[[nodiscard]] [[gnu::always_inline]] friend Mask operator|(Mask a, Mask b) { return {a.bits.BitwiseOr(b.bits)}; }
};

/// @brief N f32 lanes on one NEON register, as Argon's vector.
/// @details Argon's float arithmetic opens with clang's strict pragma (ARGON_STRICT_FLOAT), so a lane rounds as its
/// scalar counterpart whatever the including file's float flags. min and max are `a > b ? b : a` and `a < b ? b : a`,
/// as the scalar ones (Argon's `b.Min(a)` and `b.Max(a)`), not the hardware's, which differ at equal operands (±0) and
/// NaN.
template <std::size_t N>
requires(N == 2 || N == 4)
struct Pack<f32, N> {
	using Vector = detail::ArgonF32<N>;      ///< The Argon vector.
	static constexpr std::size_t kLanes = N; ///< The lanes.
	Vector v;                                ///< The lanes.

	Pack() = default;
	/// @brief @p x in every lane, as Pack<T, N>'s converting constructor: a scalar operand broadcasts.
	template <std::same_as<f32> U>
	// A scalar converts implicitly, so that one expression compiles for a scalar and for a pack.
	// NOLINTNEXTLINE(google-explicit-constructor,cppcoreguidelines-explicit-constructor,hicpp-explicit-conversions)
	[[gnu::always_inline]] Pack(U x) : v{x} {}
	/// @brief The lanes of @p x.
	[[gnu::always_inline]] explicit Pack(Vector x) : v{x} {}

	/// @brief Lanes 0 … N−1 from @p lanes, in order.
	template <std::same_as<f32>... L>
	requires(sizeof...(L) == N)
	[[nodiscard]] [[gnu::always_inline]] static Pack of(L... lanes) {
		return Pack{Vector{lanes...}};
	}
	[[nodiscard]] [[gnu::always_inline]] static Pack broadcast(f32 x) { return Pack{x}; }
	/// @brief Lanes 0 … N−1 from @p p[0] … @p p[N−1].
	[[nodiscard]] [[gnu::always_inline]] static Pack load(const f32* p) { return Pack{Vector::Load(p)}; }
	/// @brief Lanes 0 … N−1 to @p p[0] … @p p[N−1].
	[[gnu::always_inline]] void store(f32* p) const { v.StoreTo(p); }
	/// @brief Lane @p i.
	[[nodiscard]] [[gnu::always_inline]] f32 get(std::size_t i) const { return v.GetLane(i).Get(); }
	/// @brief Sets lane @p i to @p x.
	[[gnu::always_inline]] void set(std::size_t i, f32 x) { v = v.GetLane(i).Set(x); }
	/// @brief Stores lane @p L to @p p (vst1 to a lane): the vector is consumed as a vector, so the arithmetic that
	/// made it is not scalarised into each lane's store, as reading the lane out (get) lets the optimiser do.
	template <std::size_t L>
	requires(L < N)
	[[gnu::always_inline]] void store_lane(f32* p) const {
		Vector lanes = v;
		lanes.template StoreLaneTo<static_cast<int>(L)>(p);
	}

	[[nodiscard]] [[gnu::always_inline]] friend Pack operator+(Pack a, Pack b) { return Pack{a.v.Add(b.v)}; }
	[[nodiscard]] [[gnu::always_inline]] friend Pack operator-(Pack a, Pack b) { return Pack{a.v.Subtract(b.v)}; }
	[[nodiscard]] [[gnu::always_inline]] friend Pack operator*(Pack a, Pack b) { return Pack{a.v.Multiply(b.v)}; }
	/// @brief @p a + @p b · @p c in each lane, as the scalar @ref mul_add: fused where the target has the instruction.
	[[nodiscard]] [[gnu::always_inline]] friend Pack mul_add(Pack a, Pack b, Pack c) {
		if constexpr (kFusedMulAdd) {
			return Pack{a.v.MultiplyAddFused(b.v, c.v)};
		}
		else {
			return Pack{a.v.MultiplyAdd(b.v, c.v)};
		}
	}
	/// @brief The smaller of each lane, as `b < a ? b : a`: a compare and a select, keeping the chosen lane's bits (a
	/// denormal's among them; see detail::select_min_max, whose reason the x86 form follows).
	[[nodiscard]] [[gnu::always_inline]] friend Pack min(Pack a, Pack b) {
#if defined(__i386__) || defined(__x86_64__)
		Mask<N> take_b = b < a;
		asm("" : "+m"(take_b));
		return select(take_b, b, a);
#else
		return Pack{b.v.Min(a.v)};
#endif
	}
	/// @brief The larger of each lane, as `b > a ? b : a`, keeping the chosen lane's bits as @ref min does.
	[[nodiscard]] [[gnu::always_inline]] friend Pack max(Pack a, Pack b) {
#if defined(__i386__) || defined(__x86_64__)
		Mask<N> take_b = b > a;
		asm("" : "+m"(take_b));
		return select(take_b, b, a);
#else
		return Pack{b.v.Max(a.v)};
#endif
	}
	/// @brief |@p a|: the sign bit cleared, as std::fabs and vabs do (a bitwise and, so a host's SIMDe, whose vabs
	/// need not clear a zero's or a denormal's sign, agrees).
	[[nodiscard]] [[gnu::always_inline]] friend Pack abs(Pack a) {
		const ArgonU32<N> magnitude = a.v.template As<uint32_t>().BitwiseAnd(ArgonU32<N>{0x7fffffffU});
		return Pack{magnitude.template As<float>()};
	}
	[[nodiscard]] [[gnu::always_inline]] friend Mask<N> operator<(Pack a, Pack b) {
		return {a.v.LessThan(b.v).ToMask()};
	}
	[[nodiscard]] [[gnu::always_inline]] friend Mask<N> operator>(Pack a, Pack b) {
		return {a.v.GreaterThan(b.v).ToMask()};
	}
	[[nodiscard]] [[gnu::always_inline]] friend Mask<N> operator<=(Pack a, Pack b) {
		return {a.v.LessThanOrEqual(b.v).ToMask()};
	}
	[[nodiscard]] [[gnu::always_inline]] friend Mask<N> operator>=(Pack a, Pack b) {
		return {a.v.GreaterThanOrEqual(b.v).ToMask()};
	}
	/// @brief The integer part of each lane of @p a, which must be in [0, 2^23): ⌊a⌋ there. Exact: a convert to int32
	/// and back, so the Cortex-A9 (no vrndm) needs no per-lane library call.
	[[nodiscard]] [[gnu::always_inline]] friend Pack trunc_nonnegative(Pack a) {
		for (std::size_t i = 0; i < N; ++i) {
			deluge::contract::audit(a.get(i) >= 0.f && a.get(i) < 8388608.f);
		}
		auto whole = a.v.template ConvertTo<int32_t>();
		return Pack{whole.template ConvertTo<float>()};
	}
	/// @brief @p a's lanes moved up by @p K: lane i is a's lane i − K, the lowest K lanes zero. No float arithmetic: a
	/// vext against zero.
	template <std::size_t K>
	requires(K < N)
	[[nodiscard]] [[gnu::always_inline]] friend Pack shift_up(Pack a) {
		if constexpr (K == 0) {
			return a;
		}
		else {
			return Pack{Vector{0.f}.template Extract<static_cast<int>(N - K)>(a.v)};
		}
	}
	/// @brief @p a's lanes moved down by @p K: lane i is a's lane i + K, the highest K lanes zero. No float arithmetic:
	/// a vext against zero.
	template <std::size_t K>
	requires(K < N)
	[[nodiscard]] [[gnu::always_inline]] friend Pack shift_down(Pack a) {
		if constexpr (K == 0) {
			return a;
		}
		else {
			return Pack{a.v.template Extract<static_cast<int>(K)>(Vector{0.f})};
		}
	}
	/// @brief @p a's lane @p K in every lane. No float arithmetic: a vdup from the lane.
	template <std::size_t K>
	requires(K < N)
	[[nodiscard]] [[gnu::always_inline]] friend Pack broadcast(Pack a) {
		Vector lanes = a.v;
		return Pack{Vector{lanes.template GetLane<K>()}};
	}
	/// @brief @p a where @p m holds, @p b elsewhere.
	[[nodiscard]] [[gnu::always_inline]] friend Pack select(Mask<N> m, Pack a, Pack b) {
		// A predicate's Select, not the mask's bit blend: the optimiser keeps it as a select (vbsl), where nested
		// blends fold into AND/BIC/ORR and change how it unrolls the loops around them.
		return Pack{argon::Predicate<typename ArgonU32<N>::vector_type>::FromMask(m.bits).Select(a.v, b.v)};
	}
	/// @brief Lane i is `base[index.get(i)]`. No float arithmetic: N scalar loads.
	/// @pre Every index is a non-negative integer held in f32 and inside the table (audited up to
	/// non-negativity and integrality; the upper bound is the caller's).
	[[nodiscard]] [[gnu::always_inline]] friend Pack gather(const f32* base, Pack index) {
		// The indices converted as one vector (vcvt) and read out as integers (vmov r, d[x]): converted lane by lane,
		// the compiler scalarises the arithmetic that made them too. Not through to_array either: a NEON store read
		// back by scalar loads stalls the A9.
		auto at = index.v.template ConvertTo<uint32_t>();
		std::array<f32, N> out;
		for (std::size_t i = 0; i < N; ++i) {
			deluge::contract::audit(index.get(i) >= 0.f && index.get(i) == std::floor(index.get(i)));
			out[i] = base[at.GetLane(i).Get()];
		}
		return load(out.data());
	}
	/// @brief Lane i is stored to `base[index.get(i)]`, lane 0 first. No float arithmetic: N scalar stores, so where
	/// two lanes share an index the higher lane's value is the one left.
	/// @pre As @ref gather's.
	[[gnu::always_inline]] friend void scatter(f32* base, Pack index, Pack value) {
		auto at = index.v.template ConvertTo<uint32_t>(); // as gather's
		for (std::size_t i = 0; i < N; ++i) {
			deluge::contract::audit(index.get(i) >= 0.f && index.get(i) == std::floor(index.get(i)));
			base[at.GetLane(i).Get()] = value.get(i);
		}
	}
	/// @brief The largest lane, as a chain of the scalar max from lane 0. No rounding; NaN-free lanes assumed
	/// (asserted).
	[[nodiscard]] [[gnu::always_inline]] friend f32 max_lane(Pack a) {
		f32 m = a.get(0);
		for (std::size_t i = 0; i < N; ++i) {
			const f32 x = a.get(i);
			deluge::contract::audit(!std::isnan(x));
			m = m < x ? x : m;
		}
		return m;
	}
	/// @brief Each lane's reciprocal, as the scalar @ref reciprocal takes it: VRECPE and two VRECPS steps on NEON,
	/// their emulation lane by lane elsewhere.
	[[nodiscard]] [[gnu::always_inline]] friend Pack reciprocal(Pack x) {
#ifdef __ARM_NEON
		Vector e = x.v.ReciprocalEstimate();
		e = e.Multiply(x.v.ReciprocalStep(e));
		e = e.Multiply(x.v.ReciprocalStep(e));
		return Pack{e};
#else
		Pack e;
		for (std::size_t i = 0; i < N; ++i) {
			e.set(i, recip_estimate(x.get(i)));
		}
		for (int round = 0; round < 2; ++round) {
			Pack step;
			for (std::size_t i = 0; i < N; ++i) {
				step.set(i, recip_step(x.get(i), e.get(i)));
			}
			e = e * step;
		}
		return e;
#endif
	}
	/// @brief Each lane's reciprocal square root, as the scalar @ref rsqrt takes it: VRSQRTE and two VRSQRTS steps on
	/// NEON, their emulation lane by lane elsewhere.
	[[nodiscard]] [[gnu::always_inline]] friend Pack rsqrt(Pack x) {
#ifdef __ARM_NEON
		Vector e = x.v.ReciprocalSqrtEstimate();
		e = e.Multiply(x.v.Multiply(e).ReciprocalSqrtStep(e));
		e = e.Multiply(x.v.Multiply(e).ReciprocalSqrtStep(e));
		return Pack{e};
#else
		Pack e;
		for (std::size_t i = 0; i < N; ++i) {
			e.set(i, rsqrt_estimate(x.get(i)));
		}
		for (int round = 0; round < 2; ++round) {
			const Pack xe = x * e;
			Pack step;
			for (std::size_t i = 0; i < N; ++i) {
				step.set(i, rsqrt_step(xe.get(i), e.get(i)));
			}
			e = e * step;
		}
		return e;
#endif
	}
	/// @brief The lanes' sum, lane 0 first, then each next lane added in order.
	[[nodiscard]] [[gnu::always_inline]] friend f32 sum(Pack a) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		f32 s = a.get(0);
		for (std::size_t i = 1; i < N; ++i) {
			s = s + a.get(i);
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
	else if constexpr (V::kLanes == 4) {
		return V::of(0.f, 1.f, 2.f, 3.f);
	}
	else {
		return V::of(0.f, 1.f);
	}
}

/// @brief Lanes 0 and 1 of @p v.
[[nodiscard]] [[gnu::always_inline]] inline Pack<f32, 2> low(Pack<f32, 4> v) {
	return Pack<f32, 2>{v.v.GetLow()};
}
/// @brief Lanes 2 and 3 of @p v.
[[nodiscard]] [[gnu::always_inline]] inline Pack<f32, 2> high(Pack<f32, 4> v) {
	return Pack<f32, 2>{v.v.GetHigh()};
}
/// @brief @p v's two lanes swapped.
[[nodiscard]] [[gnu::always_inline]] inline Pack<f32, 2> swapped(Pack<f32, 2> v) {
	return Pack<f32, 2>{v.v.Reverse64bit()};
}

/// @brief Whether any lane of @p m holds. No float arithmetic: an OR of the lanes' bits.
/// @details The lanes reduce in the vector domain (the halves ORed, then a pairwise maximum of the unsigned lanes) so
/// that one lane crosses to the core; reading every lane costs a transfer each on the A9.
template <std::size_t N>
[[nodiscard]] [[gnu::always_inline]] inline bool any(Mask<N> m) {
	if constexpr (N == 4) {
		const ArgonU32<2> halves = m.bits.GetLow().BitwiseOr(m.bits.GetHigh());
		return halves.PairwiseMax(halves).GetLane(0).Get() != 0;
	}
	else {
		return m.bits.PairwiseMax(m.bits).GetLane(0).Get() != 0;
	}
}

/// @brief Transposes @p m in place: lane c of row r becomes lane r of row c.
template <std::size_t N>
[[gnu::always_inline]] inline void transpose(std::array<Pack<f32, N>, N>& m) {
	using P = Pack<f32, N>;
	if constexpr (N == 2) {
		const auto rows = m[0].v.ZipWith(m[1].v);
		m[0] = P{rows[0]};
		m[1] = P{rows[1]};
	}
	else {
		// Rows a, b, c, d: transpose each 2×2 block of a with b and of c with d (vtrn), then pair the blocks' halves.
		const auto ab = m[0].v.TransposeWith(m[1].v); // a0 b0 a2 b2 | a1 b1 a3 b3
		const auto cd = m[2].v.TransposeWith(m[3].v); // c0 d0 c2 d2 | c1 d1 c3 d3
		m[0] = P{ab[0].GetLow().CombineWith(cd[0].GetLow())};
		m[1] = P{ab[1].GetLow().CombineWith(cd[1].GetLow())};
		m[2] = P{ab[0].GetHigh().CombineWith(cd[0].GetHigh())};
		m[3] = P{ab[1].GetHigh().CombineWith(cd[1].GetHigh())};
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
