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
/// @brief The band-limited triangle set: the saw set's layout, so saw_band_for picks a band for either.
export module deluge.dsp.fp.osc:tri_bands;

import std.compat;
import deluge.base.contract;
import deluge.dsp.core;
import :saw_bands;

export namespace deluge::dsp::fp {

/// @brief Bands in the triangle set: band b holds the odd harmonics up to 2^(10 − b).
inline constexpr std::size_t kTriBands = kSawBands;

} // namespace deluge::dsp::fp

namespace deluge::dsp::fp::detail {
// NOLINTBEGIN(cppcoreguidelines-avoid-non-const-global-variables,bugprone-dynamic-static-initializers): written once,
// by build_tri_bands().
/// The set's storage: @ref kTriBands bands of `band_size(b) + 1` samples, in SDRAM on the device (all-zero until
/// build_tri_bands() writes it).
extern std::array<f32, kBandSetSize> tri_band_storage;
/// Whether build_tri_bands() has filled the storage.
extern bool tri_bands_built;
// NOLINTEND(cppcoreguidelines-avoid-non-const-global-variables,bugprone-dynamic-static-initializers)
} // namespace deluge::dsp::fp::detail

export namespace deluge::dsp::fp {

/// @brief Fills the triangle bands, as build_saw_bands() fills the saws: once, off the audio tier, with about 4 KB of
/// stack to spare for the sine table; a second call does nothing.
/// @details Band b's sample i is `(8/π²) Σ (−1)^((h−1)/2) sin(2π h i / band_size(b)) / h²` over odd h ≤ 2^(10 − b):
/// 0 at i = 0, +1 at a quarter cycle. Each sample is summed in double from the sparsest band to the richest, each band
/// adding its new harmonics to the band before, then stored as f32; its last sample repeats its first.
void build_tri_bands();

/// @brief The triangle bands: @ref kTriBands bands of `band_size(b) + 1` samples, one after another (band_offset).
/// @pre build_tri_bands() has run.
[[nodiscard]] [[gnu::always_inline]] inline const f32* tri_bands() {
	deluge::contract::audit(detail::tri_bands_built);
	return detail::tri_band_storage.data();
}

} // namespace deluge::dsp::fp
