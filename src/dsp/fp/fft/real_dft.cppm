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

export module deluge.dsp.fp.fft:real_dft;

import std;
import deluge.dsp.core;
import :complex;

export namespace deluge::dsp::fp::fft {

/// @brief Bins 0 … out.size() − 1 of the unscaled N-point DFT of the real @p in, any N (the length of @p in), with
///        RealFft::forward's scale: X_k = Σ x_n e^(−2πikn/N), accumulated in double. For a wavetable cycle whose
///        length is not a power of two. Allocates nothing.
void real_dft(std::span<const f32> in, std::span<Complex> out);

} // namespace deluge::dsp::fp::fft
