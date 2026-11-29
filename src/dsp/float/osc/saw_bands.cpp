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
#include "dsp/float/osc/saw_bands.h"

#include "board_config.h"
#include "dsp/float/osc/detail/quarter_sine.h"

#include <array>
#include <numbers>

namespace deluge::dsp::fp {

namespace detail {
// NOLINTBEGIN(cppcoreguidelines-avoid-non-const-global-variables): written once, by build_saw_bands().
// The 90 KB set lives in SDRAM on the device: on-chip it did not fit the bench image's link. It is all-zero until
// build_saw_bands() fills it at run time, so placing it in the zeroed .sdram_bss section is legal.
PLACE_SDRAM_BSS std::array<f32, kSawBands*(kSawBandSize + 1)> saw_band_storage;
bool saw_bands_built = false;
// NOLINTEND(cppcoreguidelines-avoid-non-const-global-variables)
} // namespace detail

namespace {

constexpr std::size_t kBandStride = kSawBandSize + 1;

} // namespace

void build_saw_bands() {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	if (detail::saw_bands_built) {
		return;
	}
	// About 4 KB, on the caller's stack for the one build (at boot, off the audio tier) rather than in .bss for the
	// image's life.
	const detail::QuarterSine sine;
	const double scale = -2.0 / std::numbers::pi;
	for (std::size_t i = 0; i < kBandStride; ++i) {
		// Band 10 holds harmonic 1; band b adds the harmonics above 2^(9 − b) up to 2^(10 − b).
		double sum = 0.0;
		std::size_t h = 1;
		for (std::size_t band = kSawBands; band-- > 0;) {
			const std::size_t top = std::size_t{1} << (kSawBands - 1 - band);
			for (; h <= top; ++h) {
				sum += sine.at((h * i) % kSawBandSize) / static_cast<double>(h);
			}
			detail::saw_band_storage[(band * kBandStride) + i] = static_cast<f32>(scale * sum);
		}
	}
	detail::saw_bands_built = true;
}

std::size_t saw_band_for(f32 inc) {
	std::size_t band = 0;
	// Each test multiplies by a power of two, so it is exact.
	while (band < kSawBands - 1 && static_cast<f32>(std::size_t{1} << (kSawBands - 1 - band)) * inc >= 0.5f) {
		++band;
	}
	return band;
}

} // namespace deluge::dsp::fp
