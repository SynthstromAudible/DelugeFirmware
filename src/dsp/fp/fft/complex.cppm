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
/// @brief fp::fft::Complex: one complex value of the float FFT.
export module deluge.dsp.fp.fft:complex;

import std;
import deluge.dsp.core;

export namespace deluge::dsp::fp::fft {

/// @brief A complex value: real part, imaginary part.
struct Complex {
	f32 r; ///< The real part.
	f32 i; ///< The imaginary part.
};
static_assert(sizeof(Complex) == 2 * sizeof(f32) && std::is_trivially_copyable_v<Complex>);

} // namespace deluge::dsp::fp::fft
