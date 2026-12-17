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

#include "dsp/float/fft/real_dft.h"
#include "dsp/core/sample.h"
#include "dsp/float/fft/complex.h"

#include <cmath>
#include <cstddef>
#include <numbers>
#include <span>

namespace deluge::dsp::fp::fft {

void real_dft(std::span<const f32> in, std::span<Complex> out) {
	const std::size_t n = in.size();
	constexpr std::size_t kReseed = 1024; // steps between exact rotations: the recurrence's drift stays below 1e-12
	for (std::size_t k = 0; k < out.size(); ++k) {
		const double step = -2.0 * std::numbers::pi * static_cast<double>(k) / static_cast<double>(n);
		const double step_c = std::cos(step);
		const double step_s = std::sin(step);
		double c = 1.0;
		double s = 0.0;
		double re = 0.0;
		double im = 0.0;
		for (std::size_t j = 0; j < n; ++j) {
			if (j % kReseed == 0) {
				const double a = -2.0 * std::numbers::pi * static_cast<double>((k * j) % n) / static_cast<double>(n);
				c = std::cos(a);
				s = std::sin(a);
			}
			re += static_cast<double>(in[j]) * c;
			im += static_cast<double>(in[j]) * s;
			const double next_c = (c * step_c) - (s * step_s);
			s = (s * step_c) + (c * step_s);
			c = next_c;
		}
		out[k] = {.r = static_cast<f32>(re), .i = static_cast<f32>(im)};
	}
}

} // namespace deluge::dsp::fp::fft
