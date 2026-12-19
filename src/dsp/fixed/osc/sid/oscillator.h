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

#include "dsp/fixed/osc/sid/waves.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

/// @file
/// @brief A pair of SID oscillators, as one Deluge voice's unison part plays them.
///
/// Each is one of the chip's voices' waveform generators, read once a sample rather than clocked at 1 MHz: its phase
/// is the chip's accumulator, its output the chip's 12 bits for that phase (waves.h), its noise the chip's 23-bit
/// register, stepped as the accumulator's bit 19 rises. Between them, as between the chip's voices:
///  - Hard sync: oscillator 1 restarts as oscillator 0's top bit rises (the chip's voice 2 to voice 1)
///  - Ring modulation: an oscillator's triangle is flipped while the other's top bit is set (voice 1 by voice 3, voice
///    2 by voice 1). Only the waves read from the triangle change (rings())
///
/// The plain waves but noise (cores.h's has_core()) are rendered by the complex engine's driver (analog/driver.h), its
/// sync too; the rest by the SID's own renderer here. Either way the same: the band limiting and DC below.
///
/// Then what the chip doesn't do, for a synth's oscillator:
///  - Band limiting: each jump in the output (the saw's wrap, the pulse's edges, a sync's restart, a ring's flip) is
///    smoothed with a polyBLEP, its size read from the wave itself, so the combined waves have it too. The noise has
///    none. So everything comes out one sample late: a jump's correction reaches back a sample
///  - No DC: each wave's mean over a cycle at the pulse width (wave_mean()) is taken off. The chip's output has a lot
///    (the 6581's especially), which the Deluge's envelopes would make into thumps
///
/// Full scale is the 12 bits' range: a saw goes ±1.
namespace deluge::dsp::fixed::sid {

/// The longest block rendered in one go (a longer one is rendered in pieces)
inline constexpr size_t kMaxBlock = 128;

/// What an oscillator keeps between blocks
struct OscillatorState {
	/// The chip's noise register at reset
	static constexpr uint32_t kNoiseSeed = 0x7FFFF8;

	uint32_t phase = 0;          ///< At its last sample: UQ32, the chip's accumulator in its top 24 bits
	uint32_t noise = kNoiseSeed; ///< The 23-bit noise register
	float held = 0.f;            ///< Its last sample, not output yet (a jump's correction can still reach it)

	static constexpr OscillatorState starting_at(uint32_t start_phase) {
		return {.phase = start_phase, .noise = kNoiseSeed, .held = 0.f};
	}
};

/// An oscillator for a block. No defaults: fill in every field
struct OscillatorSetup {
	Wave wave;
	Chip chip;
	/// Its phase increment, UQ32, below 2^31. 0 holds it where it is
	uint32_t increment;
	/// The chip's 12-bit pulse width register: the pulse is high from this saw position (of 4096) to the cycle's end
	uint32_t pulse_width;
	/// Ring modulated by the other oscillator
	bool ring;
	/// Whether to band limit it (it can be left off where aliasing can't be heard, or the CPU is short)
	bool band_limit;
	/// Its level in the output, ramped across the block: the output gets its wave (full scale ±1) times this. 0 all
	/// block: not heard, though it still runs, for the other's sync or ring
	float gain_start;
	float gain_end;
	OscillatorState* state;
};

/// Whether render_pair() adds to its output or overwrites it
enum class Output : uint8_t {
	REPLACE,
	ADD,
};

/// render_pair()'s working memory: the caller keeps one (they render one after another, so every voice can share it)
struct Scratch {
	std::array<float, kMaxBlock + 1> samples;  ///< The held sample, then the block's
	std::array<uint32_t, kMaxBlock> phases[2]; ///< Each oscillator's phases, for the other's sync or ring
	/// A ringed core's ±1 for each output sample, and the one after the block (oscillator.cpp's RingFlips)
	alignas(16) std::array<float, kMaxBlock + 8> multipliers;
};

/// Render one unison part's block: both oscillators at their gains into @p out (Q31)
/// @param oscillators Each oscillator, null if it isn't there at all
/// @param sync Whether oscillator 1 is hard synced to oscillator 0
/// @param out Its storage must have room for its length rounded up to 4: a plain wave's last vector is written whole
/// (past the block with whatever's there), as the VA engine's render_part() writes it
void render_pair(const std::array<const OscillatorSetup*, 2>& oscillators, bool sync, std::span<int32_t> out,
                 Output output, Scratch& scratch);

} // namespace deluge::dsp::fixed::sid
