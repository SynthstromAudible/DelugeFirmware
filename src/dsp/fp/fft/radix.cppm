/*
 * Derived from Ne10's float32 FFT kernels (modules/dsp/NE10_fft_float32.neonintrinsic.c and
 * NE10_rfft_float32.neonintrinsic.c), under its licence:
 *
 *   Copyright 2013-16 ARM Limited and Contributors.
 *   All rights reserved.
 *
 *   Redistribution and use in source and binary forms, with or without
 *   modification, are permitted provided that the following conditions are met:
 *     * Redistributions of source code must retain the above copyright
 *       notice, this list of conditions and the following disclaimer.
 *     * Redistributions in binary form must reproduce the above copyright
 *       notice, this list of conditions and the following disclaimer in the
 *       documentation and/or other materials provided with the distribution.
 *     * Neither the name of ARM Limited nor the
 *       names of its contributors may be used to endorse or promote products
 *       derived from this software without specific prior written permission.
 *
 *   THIS SOFTWARE IS PROVIDED BY ARM LIMITED AND CONTRIBUTORS "AS IS" AND
 *   ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
 *   WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
 *   DISCLAIMED. IN NO EVENT SHALL ARM LIMITED AND CONTRIBUTORS BE LIABLE FOR ANY
 *   DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES
 *   (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
 *   LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND
 *   ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 *   (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
 *   SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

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
/// @brief The float FFT's radix kernels, stage loop and real splits: the fixed transform's (dsp/fixed/fft/radix.cppm),
/// over float, where every product is a plain multiply and the splits' halving a multiply by ½.
export module deluge.dsp.fp.fft:radix;

import std.compat;
import argon;
import deluge.dsp.core;
import :complex;
import :twiddles;

namespace deluge::dsp::fp::fft::detail {

enum class Direction : uint8_t { FORWARD, INVERSE };

using V = Argon<float>;

/// @brief Four complex values de-interleaved: their real parts and their imaginary parts.
struct Pair {
	V r; ///< The real parts.
	V i; ///< The imaginary parts.
};

/// @brief Two vectors a permutation returns, unpacked without indexing the array.
struct Two {
	V first;  ///< The first.
	V second; ///< The second.
};

[[nodiscard, gnu::always_inline]] inline Pair load2(const f32* p) {
	const std::array<V, 2> ri = V::LoadInterleaved<2>(p);
	static_assert(sizeof(Pair) == sizeof(ri));
	return __builtin_bit_cast(Pair, ri);
}

[[gnu::always_inline]] inline void store2(f32* p, Pair x) {
	argon::store_interleaved(p, x.r, x.i);
}

[[nodiscard, gnu::always_inline]] inline Two two(std::array<V, 2> v) {
	static_assert(sizeof(Two) == sizeof(v));
	return __builtin_bit_cast(Two, v);
}

[[nodiscard, gnu::always_inline]] inline const f32* words(const Complex* c) {
	return reinterpret_cast<const f32*>(c);
}

[[nodiscard, gnu::always_inline]] inline f32* words(Complex* c) {
	return reinterpret_cast<f32*>(c);
}

/// @brief Four butterflies' outputs, one per lane of each, regrouped so that each of the four results holds one
///        butterfly's four outputs in order: the 4×4 transpose a stage's lanes take on their way to memory.
[[nodiscard, gnu::always_inline]] inline std::array<Pair, 4> transpose(Pair o0, Pair o1, Pair o2, Pair o3) {
	const Two r01 = two(o0.r.TransposeWith(o1.r));
	const Two i01 = two(o0.i.TransposeWith(o1.i));
	const Two r23 = two(o2.r.TransposeWith(o3.r));
	const Two i23 = two(o2.i.TransposeWith(o3.i));
	return {{
	    {.r = V::Combine(r01.first.GetLow(), r23.first.GetLow()),
		 .i = V::Combine(i01.first.GetLow(), i23.first.GetLow())},
	    {.r = V::Combine(r01.second.GetLow(), r23.second.GetLow()),
		 .i = V::Combine(i01.second.GetLow(), i23.second.GetLow())},
	    {.r = V::Combine(r01.first.GetHigh(), r23.first.GetHigh()),
		 .i = V::Combine(i01.first.GetHigh(), i23.first.GetHigh())},
	    {.r = V::Combine(r01.second.GetHigh(), r23.second.GetHigh()),
		 .i = V::Combine(i01.second.GetHigh(), i23.second.GetHigh())},
	}};
}

/// @brief A first stage of radix 8, four butterflies per pass: inputs @p stride apart, outputs in groups of eight.
template <Direction D>
[[gnu::always_inline]] inline void radix8x4(Complex* out, const Complex* in, int32_t stride) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const f32* src = words(in);
	f32* dst = words(out);
	const int32_t src_step = stride * 2;
	const V tw_81{0.70710678118654752f};   // √½
	const V tw_81n{-0.70710678118654752f}; // −√½
	for (int32_t f = 0; f < stride; f += 4) {
		const Pair in0 = load2(src);
		const Pair in2 = load2(src + src_step);
		const Pair in4 = load2(src + (2 * src_step));
		const Pair in6 = load2(src + (3 * src_step));
		const Pair in1 = load2(src + (4 * src_step));
		const Pair in3 = load2(src + (5 * src_step));
		const Pair in5 = load2(src + (6 * src_step));
		const Pair in7 = load2(src + (7 * src_step));
		src += 8;

		const V sin0_r = in0.r.Add(in1.r);
		const V sin0_i = in0.i.Add(in1.i);
		const V sin1_r = in0.r.Subtract(in1.r);
		const V sin1_i = in0.i.Subtract(in1.i);
		const V sin2_r = in2.r.Add(in3.r);
		const V sin2_i = in2.i.Add(in3.i);
		const V sin3_r = in2.r.Subtract(in3.r);
		const V sin3_i = in2.i.Subtract(in3.i);
		const V sin4_r = in4.r.Add(in5.r);
		const V sin4_i = in4.i.Add(in5.i);
		const V sin5_r = in4.r.Subtract(in5.r);
		const V sin5_i = in4.i.Subtract(in5.i);
		const V sin6_r = in6.r.Add(in7.r);
		const V sin6_i = in6.i.Add(in7.i);
		const V sin7_r = in6.r.Subtract(in7.r);
		const V sin7_i = in6.i.Subtract(in7.i);

		// The odd inputs' rotations: by ∓i, and by √½ (1 ∓ i) and √½ (−1 ∓ i).
		V s5_r;
		V s5_i;
		V s3_r;
		V s3_i;
		V s7_r;
		V s7_i;
		if constexpr (D == Direction::FORWARD) {
			s5_r = sin5_i;
			s5_i = sin5_r.Negate();
			s3_r = sin3_r.Add(sin3_i);
			s3_i = sin3_i.Subtract(sin3_r);
			s7_r = sin7_r.Subtract(sin7_i);
			s7_i = sin7_i.Add(sin7_r);
		}
		else {
			s5_r = sin5_i.Negate();
			s5_i = sin5_r;
			s3_r = sin3_r.Subtract(sin3_i);
			s3_i = sin3_i.Add(sin3_r);
			s7_r = sin7_r.Add(sin7_i);
			s7_i = sin7_i.Subtract(sin7_r);
		}
		s3_r = s3_r.Multiply(tw_81);
		s3_i = s3_i.Multiply(tw_81);
		s7_r = s7_r.Multiply(tw_81n);
		s7_i = s7_i.Multiply(tw_81n);

		const V s8_r = sin0_r.Add(sin4_r);
		const V s8_i = sin0_i.Add(sin4_i);
		const V s9_r = sin1_r.Add(s5_r);
		const V s9_i = sin1_i.Add(s5_i);
		const V s10_r = sin0_r.Subtract(sin4_r);
		const V s10_i = sin0_i.Subtract(sin4_i);
		const V s11_r = sin1_r.Subtract(s5_r);
		const V s11_i = sin1_i.Subtract(s5_i);
		const V s12_r = sin2_r.Add(sin6_r);
		const V s12_i = sin2_i.Add(sin6_i);
		const V s13_r = s3_r.Add(s7_r);
		const V s13_i = s3_i.Add(s7_i);
		const V s14_r = sin2_r.Subtract(sin6_r);
		const V s14_i = sin2_i.Subtract(sin6_i);
		const V s15_r = s3_r.Subtract(s7_r);
		const V s15_i = s3_i.Subtract(s7_i);
		const Pair out4{.r = s8_r.Subtract(s12_r), .i = s8_i.Subtract(s12_i)};
		const Pair out5{.r = s9_r.Subtract(s13_r), .i = s9_i.Subtract(s13_i)};
		const Pair out0{.r = s8_r.Add(s12_r), .i = s8_i.Add(s12_i)};
		const Pair out1{.r = s9_r.Add(s13_r), .i = s9_i.Add(s13_i)};
		Pair out2;
		Pair out3;
		Pair out6;
		Pair out7;
		if constexpr (D == Direction::FORWARD) {
			out2 = {.r = s10_r.Add(s14_i), .i = s10_i.Subtract(s14_r)};
			out3 = {.r = s11_r.Add(s15_i), .i = s11_i.Subtract(s15_r)};
			out6 = {.r = s10_r.Subtract(s14_i), .i = s10_i.Add(s14_r)};
			out7 = {.r = s11_r.Subtract(s15_i), .i = s11_i.Add(s15_r)};
		}
		else {
			out2 = {.r = s10_r.Subtract(s14_i), .i = s10_i.Add(s14_r)};
			out3 = {.r = s11_r.Subtract(s15_i), .i = s11_i.Add(s15_r)};
			out6 = {.r = s10_r.Add(s14_i), .i = s10_i.Subtract(s14_r)};
			out7 = {.r = s11_r.Add(s15_i), .i = s11_i.Subtract(s15_r)};
		}

		const std::array<Pair, 4> low = transpose(out0, out1, out2, out3);
		const std::array<Pair, 4> high = transpose(out4, out5, out6, out7);
		store2(dst, low[0]);
		store2(dst + 8, high[0]);
		store2(dst + 16, low[1]);
		store2(dst + 24, high[1]);
		store2(dst + 32, low[2]);
		store2(dst + 40, high[2]);
		store2(dst + 48, low[3]);
		store2(dst + 56, high[3]);
		dst += 64;
	}
}

/// @brief A first stage of radix 4, four butterflies per pass, without twiddles: inputs @p stride apart, outputs in
///        groups of four.
template <Direction D>
[[gnu::always_inline]] inline void radix4x4_first(Complex* out, const Complex* in, int32_t stride) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const f32* src = words(in);
	f32* dst = words(out);
	const int32_t src_step = stride * 2;
	for (int32_t f = 0; f < stride; f += 4) {
		const Pair in0 = load2(src);
		const Pair in1 = load2(src + src_step);
		const Pair in2 = load2(src + (2 * src_step));
		const Pair in3 = load2(src + (3 * src_step));
		src += 8;
		const V s0_r = in0.r.Add(in2.r);
		const V s0_i = in0.i.Add(in2.i);
		const V s1_r = in0.r.Subtract(in2.r);
		const V s1_i = in0.i.Subtract(in2.i);
		const V s2_r = in1.r.Add(in3.r);
		const V s2_i = in1.i.Add(in3.i);
		const V s3_r = in1.r.Subtract(in3.r);
		const V s3_i = in1.i.Subtract(in3.i);
		const Pair out2{.r = s0_r.Subtract(s2_r), .i = s0_i.Subtract(s2_i)};
		const Pair out0{.r = s0_r.Add(s2_r), .i = s0_i.Add(s2_i)};
		const Pair out1 = D == Direction::FORWARD ? Pair{.r = s1_r.Add(s3_i), .i = s1_i.Subtract(s3_r)}
		                                          : Pair{.r = s1_r.Subtract(s3_i), .i = s1_i.Add(s3_r)};
		const Pair out3 = D == Direction::FORWARD ? Pair{.r = s1_r.Subtract(s3_i), .i = s1_i.Add(s3_r)}
		                                          : Pair{.r = s1_r.Add(s3_i), .i = s1_i.Subtract(s3_r)};
		const std::array<Pair, 4> grouped = transpose(out0, out1, out2, out3);
		store2(dst, grouped[0]);
		store2(dst + 8, grouped[1]);
		store2(dst + 16, grouped[2]);
		store2(dst + 24, grouped[3]);
		dst += 32;
	}
}

/// @brief A later stage of radix 4, four butterflies per pass, rotating inputs 1–3 by the twiddle rows at @p tw
///        (forward) or by their conjugates (inverse) first. @p out may be @p in: each pass reads before it writes.
///        Out of line, as the fixed transform's: the stage loop calls it once per group.
template <Direction D>
[[gnu::noinline]] inline void radix4x4_twiddled(Complex* out, const Complex* in, const Complex* tw, int32_t src_stride,
                                                int32_t dst_stride, int32_t mstride) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const f32* src = words(in);
	f32* dst = words(out);
	const f32* twp = words(tw);
	const int32_t src_step = src_stride * 2;
	const int32_t dst_step = dst_stride * 2;
	const int32_t tw_step = mstride * 2;
	for (int32_t m = 0; m < mstride; m += 4) {
		const Pair in0 = load2(src);
		const Pair in1 = load2(src + src_step);
		const Pair in2 = load2(src + (2 * src_step));
		const Pair in3 = load2(src + (3 * src_step));
		src += 8;
		const Pair tw0 = load2(twp);
		const Pair tw1 = load2(twp + tw_step);
		const Pair tw2 = load2(twp + (2 * tw_step));
		twp += 8;
		V s1_r = in1.r.Multiply(tw0.r);
		V s1_i = in1.i.Multiply(tw0.r);
		V s2_r = in2.r.Multiply(tw1.r);
		V s2_i = in2.i.Multiply(tw1.r);
		V s3_r = in3.r.Multiply(tw2.r);
		V s3_i = in3.i.Multiply(tw2.r);
		const V tmp0 = in1.i.Multiply(tw0.i);
		const V tmp1 = in1.r.Multiply(tw0.i);
		const V tmp2 = in2.i.Multiply(tw1.i);
		const V tmp3 = in2.r.Multiply(tw1.i);
		const V tmp4 = in3.i.Multiply(tw2.i);
		const V tmp5 = in3.r.Multiply(tw2.i);
		if constexpr (D == Direction::FORWARD) { // rotate by the twiddle
			s1_r = s1_r.Subtract(tmp0);
			s1_i = s1_i.Add(tmp1);
			s2_r = s2_r.Subtract(tmp2);
			s2_i = s2_i.Add(tmp3);
			s3_r = s3_r.Subtract(tmp4);
			s3_i = s3_i.Add(tmp5);
		}
		else { // rotate by the twiddle's conjugate
			s1_r = s1_r.Add(tmp0);
			s1_i = s1_i.Subtract(tmp1);
			s2_r = s2_r.Add(tmp2);
			s2_i = s2_i.Subtract(tmp3);
			s3_r = s3_r.Add(tmp4);
			s3_i = s3_i.Subtract(tmp5);
		}
		const V s4_r = in0.r.Add(s2_r);
		const V s4_i = in0.i.Add(s2_i);
		const V s5_r = in0.r.Subtract(s2_r);
		const V s5_i = in0.i.Subtract(s2_i);
		const V s6_r = s1_r.Add(s3_r);
		const V s6_i = s1_i.Add(s3_i);
		const V s7_r = s1_r.Subtract(s3_r);
		const V s7_i = s1_i.Subtract(s3_i);
		const Pair out2{.r = s4_r.Subtract(s6_r), .i = s4_i.Subtract(s6_i)};
		const Pair out0{.r = s4_r.Add(s6_r), .i = s4_i.Add(s6_i)};
		const Pair out1 = D == Direction::FORWARD ? Pair{.r = s5_r.Add(s7_i), .i = s5_i.Subtract(s7_r)}
		                                          : Pair{.r = s5_r.Subtract(s7_i), .i = s5_i.Add(s7_r)};
		const Pair out3 = D == Direction::FORWARD ? Pair{.r = s5_r.Subtract(s7_i), .i = s5_i.Add(s7_r)}
		                                          : Pair{.r = s5_r.Add(s7_i), .i = s5_i.Subtract(s7_r)};
		store2(dst, out0);
		store2(dst + dst_step, out1);
		store2(dst + (2 * dst_step), out2);
		store2(dst + (3 * dst_step), out3);
		dst += 8;
	}
}

/// @brief The complex transform of length factors' product (≥ 16): a first stage of radix 8 or 4, then radix-4
///        stages, ping-ponging between @p out and @p buffer, the last stage writing @p out.
template <Direction D>
[[gnu::always_inline]] inline void mixed_radix(Complex* out, const Complex* in, std::span<const int32_t> factors,
                                               const Complex* twiddles, Complex* buffer) {
	int32_t stage_count = factors[0];
	int32_t fstride = factors[1];
	int32_t mstride = factors[(stage_count * 2) - 1];
	int32_t n = factors[stage_count * 2];
	Complex* const last_out = out;
	const Complex* tw = twiddles;

	if (n == 8) {
		n = fstride * 2;
		radix8x4<D>(out, in, fstride);
	}
	else {
		radix4x4_first<D>(out, in, fstride);
		n = fstride;
	}
	fstride /= 4;
	stage_count--;
	std::swap(buffer, out);

	for (; stage_count > 1; stage_count--) {
		const Complex* stage_in = buffer;
		for (int32_t f = 0; f < fstride; f++) {
			radix4x4_twiddled<D>(&out[(f * mstride) * 4], stage_in, tw, n, mstride, mstride);
			stage_in += mstride;
		}
		tw += mstride * 3;
		mstride *= 4;
		std::swap(buffer, out);
		fstride /= 4;
	}

	if (stage_count != 0) {
		const Complex* stage_in = buffer;
		Complex* stage_out = last_out;
		for (int32_t f = 0; f < fstride; f++) {
			radix4x4_twiddled<D>(stage_out, stage_in, tw, n, n, mstride);
			stage_in += mstride;
			stage_out += mstride;
		}
	}
}

/// @brief The unscaled complex transform of the tables' half-length n (≥ 8) from @p in to @p out, @p buffer n
///        values of scratch. n = 8 runs the radix-8 stage on a padded copy: it runs four butterflies a pass, and reads
///        three values past its input.
template <Direction D>
[[gnu::always_inline]] inline void complex_transform(Complex* out, const Complex* in, const Twiddles& twiddles,
                                                     Complex* buffer) {
	if (twiddles.complex_length() == 8) {
		std::array<Complex, 11> padded{};
		std::copy_n(in, 8, padded.data());
		std::array<Complex, 32> wide{};
		radix8x4<D>(wide.data(), padded.data(), 1);
		std::copy_n(wide.data(), 8, out);
		return;
	}
	mixed_radix<D>(out, in, twiddles.factors, twiddles.stage.data(), buffer);
}

/// @brief The forward real split: from the half-length complex transform @p src (ncfft values) to the real
///        transform's ncfft + 1 bins in @p dst: X_k = ½[(Z_k + Z*_{n−k}) + W^k (Z_k − Z*_{n−k})] with the twiddle's
///        sign folded in, and the two ends from Z_0. ncfft ≥ 8.
[[gnu::always_inline]] inline void split_forward(Complex* dst, const Complex* src, const Complex* tw, int32_t ncfft) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const int32_t count = ncfft / 2;
	const Complex tdc = src[0];
	dst[0] = {.r = tdc.r + tdc.i, .i = 0.f};
	dst[ncfft] = {.r = tdc.r - tdc.i, .i = 0.f};

	const f32* low_src = words(src + 1);
	const f32* high_src = words(src + (ncfft - 4));
	const f32* twp = words(tw);
	f32* low_dst = words(dst + 1);
	f32* high_dst = words(dst + (ncfft - 4));
	const V half{0.5f};
	// Each pass takes bins k…k+3 and their mirrors ncfft−k−3…ncfft−k; the last pass writes the middle bin twice, and
	// the mirror's store, made second, is the one kept.
	for (int32_t k = 1; k <= count; k += 4) {
		const Pair fpk = load2(low_src);
		low_src += 8;
		const Pair fpnk = load2(high_src);
		high_src -= 8;
		const Pair twk = load2(twp);
		twp += 8;
		const V fpnk_r = fpnk.r.Reverse();
		const V fpnk_i = fpnk.i.Reverse().Negate();
		const V f1k_r = fpk.r.Add(fpnk_r);
		const V f1k_i = fpk.i.Add(fpnk_i);
		const V f2k_r = fpk.r.Subtract(fpnk_r);
		const V f2k_i = fpk.i.Subtract(fpnk_i);
		const V tw_r = f2k_r.Multiply(twk.r).Subtract(f2k_i.Multiply(twk.i));
		const V tw_i = f2k_r.Multiply(twk.i).Add(f2k_i.Multiply(twk.r));
		const V dst2_r = f1k_r.Subtract(tw_r).Multiply(half);
		const V dst2_i = tw_i.Subtract(f1k_i).Multiply(half);
		store2(low_dst, {.r = f1k_r.Add(tw_r).Multiply(half), .i = f1k_i.Add(tw_i).Multiply(half)});
		low_dst += 8;
		store2(high_dst, {.r = dst2_r.Reverse(), .i = dst2_i.Reverse()});
		high_dst -= 8;
	}
}

/// @brief The inverse real split: from the real transform's ncfft + 1 bins in @p src to the half-length complex
///        transform's input in @p dst (ncfft values), twice Z: the inverse round trip is then N·x. ncfft ≥ 8.
[[gnu::always_inline]] inline void split_inverse(Complex* dst, const Complex* src, const Complex* tw, int32_t ncfft) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const int32_t count = ncfft / 2;
	dst[0] = {.r = src[0].r + src[ncfft].r, .i = src[0].r - src[ncfft].r};

	const f32* low_src = words(src + 1);
	const f32* high_src = words(src + (ncfft - 4));
	const f32* twp = words(tw);
	f32* low_dst = words(dst + 1);
	f32* high_dst = words(dst + (ncfft - 4));
	// As the forward split: the middle bin's second store, the mirror's, is the one kept.
	for (int32_t k = 1; k <= count; k += 4) {
		const Pair fk = load2(low_src);
		low_src += 8;
		const Pair fnkc = load2(high_src);
		high_src -= 8;
		const Pair twk = load2(twp);
		twp += 8;
		const V fnkc_r = fnkc.r.Reverse();
		const V fnkc_i = fnkc.i.Reverse().Negate();
		const V fek_r = fk.r.Add(fnkc_r);
		const V fek_i = fk.i.Add(fnkc_i);
		const V tmp0 = fk.r.Subtract(fnkc_r);
		const V tmp1 = fk.i.Subtract(fnkc_i);
		const V fok_r = tmp0.Multiply(twk.r).Add(tmp1.Multiply(twk.i));
		const V fok_i = tmp1.Multiply(twk.r).Subtract(tmp0.Multiply(twk.i));
		const V dst2_r = fek_r.Subtract(fok_r);
		const V dst2_i = fok_i.Subtract(fek_i);
		store2(low_dst, {.r = fek_r.Add(fok_r), .i = fek_i.Add(fok_i)});
		low_dst += 8;
		store2(high_dst, {.r = dst2_r.Reverse(), .i = dst2_i.Reverse()});
		high_dst -= 8;
	}
}

} // namespace deluge::dsp::fp::fft::detail

export namespace deluge::dsp::fp::fft {

/// @brief The unscaled forward complex transform (sign −1) of the tables' half-length.
inline void complex_forward(Complex* out, const Complex* in, const Twiddles& twiddles, Complex* buffer) {
	detail::complex_transform<detail::Direction::FORWARD>(out, in, twiddles, buffer);
}

/// @brief The unscaled inverse complex transform (sign +1) of the tables' half-length.
inline void complex_inverse(Complex* out, const Complex* in, const Twiddles& twiddles, Complex* buffer) {
	detail::complex_transform<detail::Direction::INVERSE>(out, in, twiddles, buffer);
}

} // namespace deluge::dsp::fp::fft
