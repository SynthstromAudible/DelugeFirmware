/*
 * Copyright © 2014-2023 Synthstrom Audible Limited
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

import deluge.base.fixed_point;

/// @file
/// @brief The fixed-point names of deluge.base.fixed_point declared in deluge::dsp too, so DSP code and its users spell
/// them as before. A bridge until deluge.dsp.core re-exports them.
namespace deluge::dsp {
using base::add_double_sat;
using base::add_halves_sat;
using base::add_sat;
using base::add_wrap;
using base::as_clamp_then_shift;
using base::as_floor;
using base::as_round;
using base::as_sat;
using base::as_wrap;
using base::clamp_bits;
using base::clamp_high;
using base::clamp_unsigned_bits;
using base::dot;
using base::dot_acc;
using base::dot_diff;
using base::dot_wide_acc;
using base::Fixed;
using base::from_float;
using base::from_float_round;
using base::from_q16;
using base::halve_floor;
using base::halve_toward_zero;
using base::halving_add;
using base::mla;
using base::mla_r;
using base::mla_wide;
using base::mls;
using base::mls_r;
using base::mul;
using base::mul_as_sat;
using base::mul_as_wrap;
using base::mul_bottom;
using base::mul_doubling_r_sat;
using base::mul_doubling_sat;
using base::mul_r;
using base::mul_r_as_wrap;
using base::mul_top;
using base::mul_wide;
using base::narrow_floor_sat;
using base::narrow_floor_wrap;
using base::narrow_round_wrap;
using base::neg_sat;
using base::neg_wrap;
using base::Q;
using base::q;
using base::Q16;
using base::q16;
using base::Q16x2;
using base::Q64;
using base::ramp_step;
using base::reinterpret_bits;
using base::scale_pow2_sat;
using base::scale_shl_clamp_then_shift;
using base::scale_shl_sat;
using base::scale_shl_wrap;
using base::scale_shr_floor;
using base::scale_shr_round;
using base::sub_double_sat;
using base::sub_sat;
using base::sub_wrap;
using base::to_float;
using base::to_q16_sat;
using base::UQ;
using base::uq;
using base::UQ64;
using base::widen;
} // namespace deluge::dsp
