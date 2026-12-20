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
// One function per fixed-point operation, raw integers in and out, for check_codegen.py to disassemble. Built with
// the shipping image's codegen flags, once as ARM and once as Thumb-2 (the app's TUs are Thumb; the DSP library's are
// ARM).

#include "dsp/core/fixed_point_lanes.h"
#include "dsp/core/fixed_point_names.h"
#include "dsp/core/fixed_point_neon.h"
#include <cstddef>
#include <cstdint>

using namespace deluge::dsp;

namespace {
Q<31> typed31(std::int32_t v) {
	return Q<31>::from_raw(v);
}
Q<30> typed30(std::int32_t v) {
	return Q<30>::from_raw(v);
}
Q16x2<15> pair(std::uint32_t v) {
	return Q16x2<15>::from_raw(v);
}
template <class T>
[[gnu::always_inline]] inline Pack<T, 2> pack(const std::int32_t* v) {
	Pack<T, 2> p;
	for (std::size_t i = 0; i < 2; ++i) {
		p.lane[i] = T::from_raw(v[i]);
	}
	return p;
}
template <class T>
[[gnu::always_inline]] inline void unpack(Pack<T, 2> p, std::int32_t* out) {
	for (std::size_t i = 0; i < 2; ++i) {
		out[i] = p.lane[i].raw();
	}
}
} // namespace

extern "C" {
// NOLINTBEGIN(readability-identifier-naming): the names are the checker's keys.
std::int32_t probe_add_wrap(std::int32_t a, std::int32_t b) {
	return add_wrap(typed31(a), typed31(b)).raw();
}
std::int32_t probe_sub_wrap(std::int32_t a, std::int32_t b) {
	return sub_wrap(typed31(a), typed31(b)).raw();
}
std::int32_t probe_add_sat(std::int32_t a, std::int32_t b) {
	return add_sat(typed31(a), typed31(b)).raw();
}
std::int32_t probe_sub_sat(std::int32_t a, std::int32_t b) {
	return sub_sat(typed31(a), typed31(b)).raw();
}
std::int32_t probe_neg_sat(std::int32_t a) {
	return neg_sat(typed31(a)).raw();
}
std::int32_t probe_add_double_sat(std::int32_t a, std::int32_t b) {
	return add_double_sat(typed31(a), typed31(b)).raw();
}
std::int32_t probe_sub_double_sat(std::int32_t a, std::int32_t b) {
	return sub_double_sat(typed31(a), typed31(b)).raw();
}
std::int32_t probe_mul(std::int32_t a, std::int32_t b) {
	return mul(typed31(a), typed31(b)).raw();
}
std::int32_t probe_mul_r(std::int32_t a, std::int32_t b) {
	return mul_r(typed31(a), typed31(b)).raw();
}
std::int32_t probe_mla(std::int32_t c, std::int32_t a, std::int32_t b) {
	return mla(typed30(c), typed31(a), typed31(b)).raw();
}
std::int32_t probe_mla_r(std::int32_t c, std::int32_t a, std::int32_t b) {
	return mla_r(typed30(c), typed31(a), typed31(b)).raw();
}
std::int32_t probe_mls(std::int32_t c, std::int32_t a, std::int32_t b) {
	return mls(typed30(c), typed31(a), typed31(b)).raw();
}
std::int32_t probe_mls_r(std::int32_t c, std::int32_t a, std::int32_t b) {
	return mls_r(typed30(c), typed31(a), typed31(b)).raw();
}
std::int64_t probe_mul_wide(std::int32_t a, std::int32_t b) {
	return mul_wide(typed31(a), typed31(b)).raw();
}
std::int64_t probe_mla_wide(std::int64_t c, std::int32_t a, std::int32_t b) {
	return mla_wide(Q64<62>::from_raw(c), typed31(a), typed31(b)).raw();
}
std::uint32_t probe_mul_uq(std::uint32_t a, std::uint32_t b) {
	return mul(UQ<32>::from_raw(a), UQ<32>::from_raw(b)).raw();
}
std::int32_t probe_clamp_bits_24(std::int32_t a) {
	return clamp_bits<24>(typed31(a)).raw();
}
std::int32_t probe_clamp_unsigned_16(std::int32_t a) {
	return clamp_unsigned_bits<16>(typed31(a)).raw();
}
std::int32_t probe_clamp_after_shr(std::int32_t a) {
	return clamp_bits<24>(scale_shr_floor<4>(typed31(a))).raw();
}
void probe_to_q16_sat(std::int32_t a, std::int16_t* out) {
	*out = to_q16_sat(typed31(a)).raw();
}
std::int32_t probe_as_sat_1(std::int32_t a) {
	return as_sat<Q<31>>(typed30(a)).raw();
}
std::int32_t probe_as_wrap_1(std::int32_t a) {
	return as_wrap<Q<31>>(typed30(a)).raw();
}
std::int32_t probe_as_floor_3(std::int32_t a) {
	return as_floor<Q<28>>(typed31(a)).raw();
}
std::int32_t probe_mul_as_wrap(std::int32_t a, std::int32_t b) {
	return mul_as_wrap<Q<31>>(typed31(a), typed31(b)).raw();
}
std::int32_t probe_mul_r_as_wrap(std::int32_t a, std::int32_t b) {
	return mul_r_as_wrap<Q<31>>(typed31(a), typed31(b)).raw();
}
std::int32_t probe_mul_q16(std::int32_t a, std::int16_t b) {
	return mul(typed31(a), Q16<15>::from_raw(b)).raw();
}
std::int32_t probe_mul_top(std::int32_t a, std::uint32_t b) {
	return mul_top(typed31(a), pair(b)).raw();
}
std::int32_t probe_mla_q16(std::int32_t c, std::int32_t a, std::int16_t b) {
	return mla(typed30(c), typed31(a), Q16<15>::from_raw(b)).raw();
}
std::int32_t probe_dot(std::uint32_t x, std::uint32_t y) {
	return dot(pair(x), pair(y)).raw();
}
std::int32_t probe_dot_diff(std::uint32_t x, std::uint32_t y) {
	return dot_diff(pair(x), pair(y)).raw();
}
std::int32_t probe_dot_acc(std::int32_t c, std::uint32_t x, std::uint32_t y) {
	return dot_acc(typed30(c), pair(x), pair(y)).raw();
}
std::int64_t probe_dot_wide_acc(std::int64_t c, std::uint32_t x, std::uint32_t y) {
	return dot_wide_acc(Q64<30>::from_raw(c), pair(x), pair(y)).raw();
}
std::uint32_t probe_q16x2_add_sat(std::uint32_t x, std::uint32_t y) {
	return add_sat(pair(x), pair(y)).raw();
}
std::uint32_t probe_q16x2_sub_sat(std::uint32_t x, std::uint32_t y) {
	return sub_sat(pair(x), pair(y)).raw();
}
std::uint32_t probe_q16x2_halving_add(std::uint32_t x, std::uint32_t y) {
	return halving_add(pair(x), pair(y)).raw();
}
std::int32_t probe_from_float_31(float v) {
	return from_float<31>(v).raw();
}
float probe_to_float_31(std::int32_t a) {
	return to_float(typed31(a));
}
std::int32_t probe_clamp_bits_runtime(std::int32_t a, int n) {
	return clamp_bits(typed31(a), n).raw();
}
std::int32_t probe_narrow_floor_sat(std::int64_t a) {
	return narrow_floor_sat<Q<31>>(Q64<62>::from_raw(a)).raw();
}
std::int32_t probe_mul_doubling_sat(std::int32_t a, std::int32_t b) {
	return mul_doubling_sat(typed31(a), typed31(b)).raw();
}
std::int32_t probe_scale_shl_sat_3(std::int32_t a) {
	return scale_shl_sat<3>(typed31(a)).raw();
}
std::int32_t probe_as_round_3(std::int32_t a) {
	return as_round<Q<28>>(typed31(a)).raw();
}
std::int32_t probe_from_float_round_31(float v) {
	return from_float_round<31>(v).raw();
}
bool probe_eq(std::int32_t a, std::int32_t b) {
	return typed31(a) == typed31(b);
}
bool probe_lt(std::int32_t a, std::int32_t b) {
	return typed31(a) < typed31(b);
}
std::int32_t probe_clamp_high(std::int32_t a, std::int32_t b) {
	return clamp_high(typed31(a), typed31(b)).raw();
}
std::int32_t probe_neg_wrap(std::int32_t a) {
	return neg_wrap(typed31(a)).raw();
}
std::uint32_t probe_pack(std::int16_t lo, std::int16_t hi) {
	return Q16x2<15>::pack(Q16<15>::from_raw(lo), Q16<15>::from_raw(hi)).raw();
}
std::int32_t probe_add_halves_sat(std::int32_t a, std::int32_t b) {
	return add_halves_sat(typed31(a), typed31(b)).raw();
}
std::int32_t probe_as_clamp_then_shift_3(std::int32_t a) {
	return as_clamp_then_shift<Q<31>>(Q<28>::from_raw(a)).raw();
}
std::int32_t probe_scale_shl_clamp_then_shift_3(std::int32_t a) {
	return scale_shl_clamp_then_shift<3>(typed31(a)).raw();
}
std::int32_t probe_scale_shl_wrap_runtime(std::int32_t a, int n) {
	return scale_shl_wrap(typed31(a), n).raw();
}
std::int32_t probe_scale_shr_floor_runtime(std::int32_t a, int n) {
	return scale_shr_floor(typed31(a), n).raw();
}
std::int32_t probe_scale_shl_clamp_then_shift_runtime(std::int32_t a, int n) {
	return scale_shl_clamp_then_shift(typed31(a), n).raw();
}
std::int32_t probe_scale_pow2_sat(std::int32_t a, int magnitude) {
	return scale_pow2_sat(typed31(a), magnitude).raw();
}
std::int32_t probe_scale_shr_round_3(std::int32_t a) {
	return scale_shr_round<3>(typed31(a)).raw();
}
std::int32_t probe_halve_toward_zero(std::int32_t a) {
	return halve_toward_zero(typed31(a)).raw();
}
std::int32_t probe_from_q16(std::int16_t a) {
	return from_q16(Q16<15>::from_raw(a)).raw();
}
std::int64_t probe_widen_9(std::int32_t a) {
	return widen<Q64<40>>(typed31(a)).raw();
}
std::int32_t probe_narrow_floor_wrap(std::int64_t a) {
	return narrow_floor_wrap<Q<31>>(Q64<62>::from_raw(a)).raw();
}
std::int32_t probe_narrow_round_wrap(std::int64_t a) {
	return narrow_round_wrap<Q<31>>(Q64<62>::from_raw(a)).raw();
}
std::int32_t probe_mul_doubling_r_sat(std::int32_t a, std::int32_t b) {
	return mul_doubling_r_sat(typed31(a), typed31(b)).raw();
}
std::int32_t probe_mul_uq_q(std::uint32_t a, std::int32_t b) {
	return mul(UQ<32>::from_raw(a), typed31(b)).raw();
}
std::int32_t probe_mul_bottom(std::int32_t a, std::uint32_t b) {
	return mul_bottom(typed31(a), pair(b)).raw();
}
std::int32_t probe_mul_as_sat(std::int32_t a, std::int32_t b) {
	return mul_as_sat<Q<31>>(typed31(a), typed31(b)).raw();
}

// Vectors: registers in and out, so each body is the one instruction.
int32x4_t probe_vec_add_wrap(int32x4_t a, int32x4_t b) {
	return add_wrap(QVec<31>::from_raw(a), QVec<31>::from_raw(b)).raw();
}
int32x4_t probe_vec_sub_wrap(int32x4_t a, int32x4_t b) {
	return sub_wrap(QVec<31>::from_raw(a), QVec<31>::from_raw(b)).raw();
}
uint32x4_t probe_vec_add_wrap_phase(uint32x4_t a, uint32x4_t b) {
	return add_wrap(UQVec<32>::from_raw(a), UQVec<32>::from_raw(b)).raw();
}
int16x8_t probe_vec_add_wrap_q16(int16x8_t a, int16x8_t b) {
	return add_wrap(Q16Vec<15>::from_raw(a), Q16Vec<15>::from_raw(b)).raw();
}
int32x4_t probe_vec_mul_doubling_sat(int32x4_t a, int32x4_t b) {
	return mul_doubling_sat(QVec<31>::from_raw(a), QVec<30>::from_raw(b)).raw();
}
int32x4_t probe_vec_mul_doubling_sat_scalar(int32x4_t a, std::int32_t b) {
	return mul_doubling_sat(QVec<31>::from_raw(a), Q<29>::from_raw(b)).raw();
}
int16x8_t probe_vec_mul_doubling_sat_q16(int16x8_t a, std::int16_t b) {
	return mul_doubling_sat(Q16Vec<15>::from_raw(a), Q16<15>::from_raw(b)).raw();
}
int32x4_t probe_vec_mul_doubling_r_sat_scalar(int32x4_t a, std::int32_t b) {
	return mul_doubling_r_sat(QVec<31>::from_raw(a), Q<30>::from_raw(b)).raw();
}
int32x4_t probe_vec_mul_doubling_r_sat(int32x4_t a, int32x4_t b) {
	return mul_doubling_r_sat(QVec<31>::from_raw(a), QVec<31>::from_raw(b)).raw();
}
int32x4_t probe_vec_mul_r(int32x4_t a, int32x4_t b) {
	return mul_r(QVec<31>::from_raw(a), QVec<31>::from_raw(b)).raw();
}
int32x4_t probe_vec_mul(int32x4_t a, int32x4_t b) {
	return mul(QVec<31>::from_raw(a), QVec<31>::from_raw(b)).raw();
}
int32x4_t probe_vec_add_pairs_wrap(int32x4_t a, int32x4_t b) {
	return add_pairs_wrap(QVec<31>::from_raw(a), QVec<31>::from_raw(b)).raw();
}
float32x4_t probe_vec_to_float_24(int32x4_t a) {
	return to_float(QVec<24>::from_raw(a));
}
int32x4_t probe_vec_from_float_24(float32x4_t a) {
	return from_float<24>(Argon<float>{a}).raw();
}
int32x4_t probe_vec_scale_shl_wrap_3(int32x4_t a) {
	return scale_shl_wrap<3>(QVec<31>::from_raw(a)).raw();
}
int32x4_t probe_vec_scale_shr_floor_3(int32x4_t a) {
	return scale_shr_floor<3>(QVec<31>::from_raw(a)).raw();
}
int32x4_t probe_vec_add_scale_shr_floor_4(int32x4_t acc, int32x4_t a) {
	return add_scale_shr_floor<4>(QVec<31>::from_raw(acc), QVec<31>::from_raw(a)).raw();
}
int32x4_t probe_vec_mul_doubling_sat_lane_1(int32x4_t a, int32x4_t b) {
	return mul_doubling_sat_lane<1>(QVec<31>::from_raw(a), QVec<29>::from_raw(b)).raw();
}
int32x4_t probe_vec_mul_doubling_sat_lane_2(int32x4_t a, int32x4_t b) {
	return mul_doubling_sat_lane<2>(QVec<31>::from_raw(a), QVec<29>::from_raw(b)).raw();
}
int32x4_t probe_vec_as_floor_3(int32x4_t a) {
	return as_floor<QVec<28>>(QVec<31>::from_raw(a)).raw();
}
int32x4_t probe_vec_reinterpret_bits(uint32x4_t a) {
	return reinterpret_bits<QVec<31>>(UQVec<32>::from_raw(a)).raw();
}
int16x4_t probe_vec_pair_lo(uint32x4_t a) {
	return Q16x2Vec<15>::from_raw(a).lo().raw();
}
int16x4_t probe_vec_pair_hi(uint32x4_t a) {
	return Q16x2Vec<15>::from_raw(a).hi().raw();
}
int32x4_t probe_vec_from_q16(int16x4_t a) {
	return from_q16(Q16Half<15>::from_raw(a)).raw();
}
int32x4_t probe_vec_mul_doubling_wide_sat(int16x4_t a, int16x4_t b) {
	return mul_doubling_wide_sat(Q16Half<15>::from_raw(a), Q16Half<15>::from_raw(b)).raw();
}
int32x4_t probe_vec_mla_doubling_wide_sat(int32x4_t acc, int16x4_t a, int16x4_t b) {
	return mla_doubling_wide_sat(QVec<31>::from_raw(acc), Q16Half<15>::from_raw(a), Q16Half<15>::from_raw(b)).raw();
}
int32x4_t probe_vec_mla_wide(int32x4_t acc, int16x8_t a, int16x8_t b) {
	const auto x = Q16Vec<15>::from_raw(a);
	const auto y = Q16Vec<15>::from_raw(b);
	return mla_wide(QVec<30>::from_raw(acc), x.hi(), y.hi()).raw();
}
std::int32_t probe_vec_sum_wrap(int32x4_t a) {
	return sum_wrap(QVec<30>::from_raw(a)).raw();
}

// Loop shapes: reported, not gated. The multiply-high family is asm at run time, which the loop vectorizer leaves
// scalar; a plain-C form would vectorize into NEON that is slower on the A9 (docs/dev/fixed_point.md).
void loop_mul_gain(std::int32_t* out, const std::int32_t* in, std::int32_t gain, int n) {
	for (int k = 0; k < n; k++) {
		out[k] = mul_as_wrap<Q<31>>(typed31(in[k]), typed31(gain)).raw();
	}
}
void loop_mul_pairs(std::int32_t* out, const std::int32_t* a, const std::int32_t* b, int n) {
	for (int k = 0; k < n; k++) {
		out[k] = mul(typed31(a[k]), typed31(b[k])).raw();
	}
}
void loop_mla_pairs(std::int32_t* acc, const std::int32_t* a, const std::int32_t* b, int n) {
	for (int k = 0; k < n; k++) {
		acc[k] = mla(typed30(acc[k]), typed31(a[k]), typed31(b[k])).raw();
	}
}
void loop_add_sat(std::int32_t* out, const std::int32_t* a, const std::int32_t* b, int n) {
	for (int k = 0; k < n; k++) {
		out[k] = add_sat(typed31(a[k]), typed31(b[k])).raw();
	}
}
// Two-lane packs: each is the scalar instruction twice, no call and no NEON.
void probe_lanes2_mul(const std::int32_t* a, const std::int32_t* b, std::int32_t* out) {
	unpack(mul(pack<Q<31>>(a), pack<Q<31>>(b)), out);
}
void probe_lanes2_mla(std::int32_t* acc, const std::int32_t* a, const std::int32_t* b) {
	unpack(mla(pack<Q<30>>(acc), pack<Q<31>>(a), pack<Q<31>>(b)), acc);
}
void probe_lanes2_add_sat(const std::int32_t* a, const std::int32_t* b, std::int32_t* out) {
	unpack(add_sat(pack<Q<31>>(a), pack<Q<31>>(b)), out);
}
void probe_lanes2_scale_shl_sat_1(const std::int32_t* a, std::int32_t* out) {
	unpack(scale_shl_sat<1>(pack<Q<31>>(a)), out);
}
// A raw pack converted to a typed one and back: the conversions are the bits alone, no instruction of their own.
void probe_lanes2_round_trip(const std::int32_t* a, std::int32_t* out) {
	Pack<std::int32_t, 2> raw;
	raw.lane[0] = a[0];
	raw.lane[1] = a[1];
	const auto back = to_raw(from_raw<Q<31>>(raw));
	out[0] = back.lane[0];
	out[1] = back.lane[1];
}
void probe_lanes2_raw_mul_r(const std::int32_t* a, const std::int32_t* b, std::int32_t* out) {
	Pack<std::int32_t, 2> x;
	Pack<std::int32_t, 2> y;
	for (std::size_t i = 0; i < 2; ++i) {
		x.lane[i] = a[i];
		y.lane[i] = b[i];
	}
	const auto r = to_raw(mul_r(from_raw<Q<31>>(x), from_raw<Q<31>>(y)));
	out[0] = r.lane[0];
	out[1] = r.lane[1];
}
// Reported, not gated: clang's SLP vectorizer pairs the two compares into NEON (vcgt.s32) in this shape.
void shape_lanes2_lt(const std::int32_t* a, const std::int32_t* b, bool* out) {
	const auto r = pack<Q<31>>(a) < pack<Q<31>>(b);
	for (std::size_t i = 0; i < 2; ++i) {
		out[i] = r.lane[i];
	}
}
// NOLINTEND(readability-identifier-naming)
}
