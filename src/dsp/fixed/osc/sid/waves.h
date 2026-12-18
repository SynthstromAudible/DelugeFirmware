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
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

/// @file
/// @brief The SID's waveforms, as reSID 0.16 has them: what each is, and the chips' sampled combined waveforms.
///
/// An oscillator's output is 12 bits, 0 to 4095, read from its phase. Here the phase is UQ32 (the chip's 24-bit
/// accumulator in the top 24 bits), so the chip's accumulator bit n is the phase's bit n + 8.
namespace deluge::dsp::fixed::sid {

/// The waveforms: the control register's waveform bits that make a sound. (Noise with any other is silent: on the chip
/// it soon empties the noise register, and reSID 0.16 outputs 0)
enum class Wave : uint8_t {
	TRIANGLE,
	SAW,
	PULSE,
	NOISE,
	SAW_TRIANGLE,
	PULSE_TRIANGLE,
	PULSE_SAW,
	PULSE_SAW_TRIANGLE,
};
inline constexpr size_t kNumWaves = 8;

/// Which chip's combined waveforms (the plain ones are the same on both)
enum class Chip : uint8_t {
	MOS6581,
	MOS8580,
};
inline constexpr size_t kNumChips = 2;

/// Whether @p wave has the pulse in it: it's 0 where the pulse is low, before the pulse width
constexpr bool has_pulse(Wave wave) {
	return wave == Wave::PULSE || wave == Wave::PULSE_TRIANGLE || wave == Wave::PULSE_SAW
	       || wave == Wave::PULSE_SAW_TRIANGLE;
}

/// Whether ring modulation changes @p wave: it flips the triangle, so only the waves read from the triangle
constexpr bool rings(Wave wave) {
	return wave == Wave::TRIANGLE || wave == Wave::PULSE_TRIANGLE;
}

/// Whether @p wave is one of the chip's combined waves, read from its sampled table
constexpr bool is_combined(Wave wave) {
	return wave == Wave::SAW_TRIANGLE || wave == Wave::PULSE_TRIANGLE || wave == Wave::PULSE_SAW
	       || wave == Wave::PULSE_SAW_TRIANGLE;
}

/// A sampled wave's 8-bit entries (the output's top 8), kept as their running sums: each the sum of the entries before
/// it. So a stretch's sum is two reads whatever its length, and an entry the difference of two. Each sum is kept
/// modulo 2^16, and every 256th exactly, which a stretch within 256 entries never needs
struct RunningSums {
	const uint16_t* sums;      ///< The sum before entry i, modulo 2^16: one more than there are entries
	const uint32_t* every_256; ///< The sum before entry 256k, exactly

	/// The sum of the entries before @p i (0 to the number of entries)
	[[nodiscard]] uint32_t before(uint32_t i) const {
		return every_256[i >> 8] + static_cast<uint16_t>(sums[i] - sums[i & ~255u]);
	}
	/// Entry @p i
	[[nodiscard]] uint32_t at(uint32_t i) const { return static_cast<uint16_t>(sums[i + 1] - sums[i]); }
};

/// A chip's combined waveforms, as reSID sampled them from the chip: each is read at the saw's 12 bits but
/// pulse+triangle, at the triangle's top 11 (combined_waves.cpp is made by make_waves.py)
struct CombinedWaves {
	RunningSums saw_triangle;       ///< 4096 entries
	RunningSums pulse_triangle;     ///< 2048
	RunningSums pulse_saw;          ///< 4096
	RunningSums pulse_saw_triangle; ///< 4096
};

extern const CombinedWaves k6581Waves;
extern const CombinedWaves k8580Waves;

inline const CombinedWaves& combined_waves(Chip chip) {
	return chip == Chip::MOS8580 ? k8580Waves : k6581Waves;
}

/// Pulse+triangle's entry at saw position @p x (0 to 4095) with the triangle's top bit flipped by @p ring: the
/// triangle's top 11 bits are x going up and 4095 − x coming down, swapped by a ring
inline uint32_t pulse_triangle_index(uint32_t x, bool ring) {
	return ((x >= 2048) != ring) ? (4095 - x) & 2047 : x & 2047;
}

/// The mean of @p wave's 12-bit output over a cycle at pulse width @p pulse_width (0 to 4095), with no ring
/// modulation or sync: its DC, which the oscillator takes off. Exact
float wave_mean(Wave wave, Chip chip, uint32_t pulse_width);

} // namespace deluge::dsp::fixed::sid
