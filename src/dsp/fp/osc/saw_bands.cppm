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
/// @brief The band-limited saw wavetable set the float table oscillator reads.
export module deluge.dsp.fp.osc:saw_bands;

import std.compat;
import deluge.base.contract;
import deluge.dsp.core;

export namespace deluge::dsp::fp {

/// @brief Samples in one cycle of the richest bands, before the repeated first sample; the sine table's resolution.
inline constexpr std::size_t kSawBandSize = 2048;
/// @brief Bands in the set: band b holds harmonics 1 … 2^(10 − b), so band 0 is the richest and band 10 a sine.
inline constexpr std::size_t kSawBands = 11;
/// @brief The fewest samples a band holds.
inline constexpr std::size_t kMinBandSize = 512;

/// @brief Band @p b's samples per cycle, before its repeated first sample: 2048 >> ⌊b/2⌋, at least kMinBandSize.
/// @details Linear interpolation errs at a band's top harmonic H by about π²H/(8N²) of full scale; halving N for every
/// two halvings of H keeps every band at or below band 0's error. The floor keeps the sparsest bands clean: an
/// unwarped saw high in pitch, and the sine at the last, stay near −92 dB (the warp alias gate's RING and AM).
[[nodiscard]] constexpr std::size_t band_size(std::size_t b) {
	return std::max(kSawBandSize >> (b / 2), kMinBandSize);
}
/// @brief log2 of band_size(@p b): a phase's top band_bits bits are its index in the band.
[[nodiscard]] constexpr uint32_t band_bits(std::size_t b) {
	return static_cast<uint32_t>(std::countr_zero(band_size(b)));
}
/// @brief Band @p b's first sample's index in a set: each band before it holds band_size + 1 samples.
[[nodiscard]] constexpr std::size_t band_offset(std::size_t b) {
	std::size_t at = 0;
	for (std::size_t k = 0; k < b; ++k) {
		at += band_size(k) + 1;
	}
	return at;
}
/// @brief Samples in a whole set.
inline constexpr std::size_t kBandSetSize = band_offset(kSawBands);

} // namespace deluge::dsp::fp

namespace deluge::dsp::fp::detail {
// NOLINTBEGIN(cppcoreguidelines-avoid-non-const-global-variables,bugprone-dynamic-static-initializers): written once,
// by build_saw_bands().
/// The set's storage: @ref kSawBands bands of `band_size(b) + 1` samples, in SDRAM on the device (all-zero until
/// build_saw_bands() writes it).
extern std::array<f32, kBandSetSize> saw_band_storage;
/// Whether build_saw_bands() has filled the storage.
extern bool saw_bands_built;
// NOLINTEND(cppcoreguidelines-avoid-non-const-global-variables,bugprone-dynamic-static-initializers)
} // namespace deluge::dsp::fp::detail

export namespace deluge::dsp::fp {

/// @brief Fills the saw bands. Call once before the first @ref saw_bands, off the audio tier, with about 4 KB of stack
/// to spare for the sine table; a second call does nothing.
/// @details Band b's sample i is `−(2/π) Σ sin(2π h i / band_size(b)) / h` over h = 1 … 2^(10 − b), the band-limited
/// form of the naive saw `2x − 1`; its last sample repeats its first so a linear interpolation at the top of the cycle
/// reads inside the band. The build uses no library function: the sines come from a table made by a rotation
/// recurrence in double (error below 1e-13), and each sample is summed in double over rising h, then stored as f32.
void build_saw_bands();

/// @brief The saw bands: @ref kSawBands bands of `band_size(b) + 1` samples, one after another (band_offset).
/// @pre build_saw_bands() has run.
[[nodiscard]] [[gnu::always_inline]] inline const f32* saw_bands() {
	deluge::contract::audit(detail::saw_bands_built);
	return detail::saw_band_storage.data();
}

/// @brief The richest band that cannot alias at phase increment @p inc.
/// @param inc The phase increment, f0/fs.
/// @return The smallest b in [0, 10] whose top harmonic h = 2^(10 − b) has `h · inc < 0.5`, or 10 when none does.
[[nodiscard]] std::size_t saw_band_for(f32 inc);

} // namespace deluge::dsp::fp
