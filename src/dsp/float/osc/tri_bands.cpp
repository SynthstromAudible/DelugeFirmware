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
#include "dsp/float/osc/tri_bands.h"

#include "board_config.h"
#include "dsp/core/sample.h"
#include "dsp/float/osc/detail/quarter_sine.h"
#include "dsp/float/osc/saw_bands.h"

#include <array>
#include <cstddef>
#include <numbers>

namespace deluge::dsp::fp {

namespace detail {
// NOLINTBEGIN(cppcoreguidelines-avoid-non-const-global-variables): written once, by build_tri_bands().
// 38 KB in SDRAM on the device, as the saw set. It is all-zero until build_tri_bands() fills it at run time, so
// placing it in the zeroed .sdram_bss section is legal.
PLACE_SDRAM_BSS std::array<f32, kBandSetSize> tri_band_storage;
bool tri_bands_built = false;
// NOLINTEND(cppcoreguidelines-avoid-non-const-global-variables)
} // namespace detail

void build_tri_bands() {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	if (detail::tri_bands_built) {
		return;
	}
	// About 4 KB, on the caller's stack for the one build (at boot, off the audio tier).
	const detail::QuarterSine sine;
	const double scale = 8.0 / (std::numbers::pi * std::numbers::pi);
	for (std::size_t band = 0; band < kTriBands; ++band) {
		const std::size_t top = std::size_t{1} << (kTriBands - 1 - band);
		const std::size_t size = band_size(band);
		const std::size_t step = kSawBandSize / size; // the sine table's stride for this band's samples
		for (std::size_t i = 0; i <= size; ++i) {
			double sum = 0.0;
			for (std::size_t h = 1; h <= top; h += 2) {
				const double term = sine.at((h * i * step) % kSawBandSize) / static_cast<double>(h * h);
				sum += ((h / 2) % 2 == 0) ? term : -term;
			}
			detail::tri_band_storage[band_offset(band) + i] = static_cast<f32>(scale * sum);
		}
	}
	detail::tri_bands_built = true;
}

} // namespace deluge::dsp::fp
