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
/// @brief deluge.base.numeric.fixed_point's names declared in deluge::dsp too: the DSP library spells its formats and
/// their operations as dsp names.
export module deluge.dsp.core:fixed_point;

export import deluge.base.numeric.fixed_point;

export namespace deluge::dsp {
using base::numeric::add_double_sat;
using base::numeric::add_halves_sat;
using base::numeric::add_sat;
using base::numeric::add_wrap;
using base::numeric::as_clamp_then_shift;
using base::numeric::as_floor;
using base::numeric::as_round;
using base::numeric::as_sat;
using base::numeric::as_wrap;
using base::numeric::clamp_bits;
using base::numeric::clamp_high;
using base::numeric::clamp_unsigned_bits;
using base::numeric::dot;
using base::numeric::dot_acc;
using base::numeric::dot_diff;
using base::numeric::dot_wide_acc;
using base::numeric::Fixed;
using base::numeric::from_float;
using base::numeric::from_float_round;
using base::numeric::from_q16;
using base::numeric::halve_floor;
using base::numeric::halve_toward_zero;
using base::numeric::halving_add;
using base::numeric::mla;
using base::numeric::mla_r;
using base::numeric::mla_wide;
using base::numeric::mls;
using base::numeric::mls_r;
using base::numeric::mul;
using base::numeric::mul_as_sat;
using base::numeric::mul_as_wrap;
using base::numeric::mul_bottom;
using base::numeric::mul_doubling_r_sat;
using base::numeric::mul_doubling_sat;
using base::numeric::mul_r;
using base::numeric::mul_r_as_wrap;
using base::numeric::mul_top;
using base::numeric::mul_wide;
using base::numeric::narrow_floor_sat;
using base::numeric::narrow_floor_wrap;
using base::numeric::narrow_round_wrap;
using base::numeric::neg_sat;
using base::numeric::neg_wrap;
using base::numeric::Q;
using base::numeric::q;
using base::numeric::Q16;
using base::numeric::q16;
using base::numeric::Q16x2;
using base::numeric::Q64;
using base::numeric::ramp_step;
using base::numeric::reinterpret_bits;
using base::numeric::scale_pow2_sat;
using base::numeric::scale_shl_clamp_then_shift;
using base::numeric::scale_shl_sat;
using base::numeric::scale_shl_wrap;
using base::numeric::scale_shr_floor;
using base::numeric::scale_shr_round;
using base::numeric::sub_double_sat;
using base::numeric::sub_sat;
using base::numeric::sub_wrap;
using base::numeric::to_float;
using base::numeric::to_q16_sat;
using base::numeric::UQ;
using base::numeric::uq;
using base::numeric::UQ64;
using base::numeric::widen;
} // namespace deluge::dsp
