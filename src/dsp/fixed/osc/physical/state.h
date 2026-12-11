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
/// @brief What the physical engine keeps between blocks, apart from the kernels so a voice can hold it without the
/// DSP headers.
namespace deluge::dsp::fixed::physical {

/// A string's delay line: kStringLength floats, a ring, with copies of its ends past them, so a read of the few
/// samples the taps want is one contiguous run of memory wherever it falls (string.h). The reads reach 3 samples
/// before the ring and 7 after it; the copies are written four at a time, so their room has 4 more each side
inline constexpr size_t kStringLength = 2048;
inline constexpr size_t kStringFront = 8; ///< Room before the ring, for copies of its end
inline constexpr size_t kStringBack = 12; ///< Room after it, for copies of its start
/// The line's storage, in floats: a string's line pointer is kStringFront into it
inline constexpr size_t kStringStorage = kStringFront + kStringLength + kStringBack;
/// The longest loop a string plays: past this its reads would reach samples already written over. 21.6 Hz
inline constexpr size_t kMaxStringPeriod = kStringLength - 8;
/// The shortest: four samples are worked out at once, each from samples at least this far back. 8.8 kHz
inline constexpr size_t kMinStringPeriod = 5;
/// From this period up, eight at once (string.h): 4.9 kHz and below
inline constexpr size_t kMinWideStringPeriod = 9;
/// Modes in a modal resonator: two vectors of four
inline constexpr size_t kNumModes = 8;

/// What an exciter keeps between blocks
struct ExciterState {
	static constexpr uint32_t kOver = 0xFFFFFFFFu;

	/// Eight noise generators, one per lane of two vectors (exciter.h's next())
	alignas(16) std::array<uint32_t, 8> noise;
	/// Samples since the strike or pluck began, or kOver once it's over (until it's retriggered)
	uint32_t position;
	/// The colour lowpass's last output
	float lowpass;
};

/// What a resonator keeps between blocks. A string's samples are in its delay line, held apart (they're big)
struct ResonatorState {
	alignas(16) std::array<float, kNumModes> modes;    ///< Each mode's last output
	alignas(16) std::array<float, kNumModes> previous; ///< And the one before
	uint32_t write;                                    ///< Where the string writes next, below kStringLength
	/// A string's excitation coming back out (string.h): this much from every sample (the line's full scale 1) ...
	float cancel;
	float cancel_left; ///< ... for this many samples more
	/// Its loudest sample lately (full scale 1): each block's, or the last's less a sixteenth if that's louder. Held
	/// across blocks because a block can fall between a bright string's passes, and a low mode's peaks
	float level;
	/// Its loudest level while it was being excited, since it was last struck: it's quiet relative to this
	float struck;
	/// Its level fell far enough below how loud it was struck, with nothing coming in: it's skipped until it's
	/// excited again
	bool quiet;
};

/// A source: an exciter and the resonator it drives
struct SourceState {
	ExciterState exciter;
	ResonatorState resonator;

	/// A source about to sound for the first time. @p seed keeps sources' noise apart
	static constexpr SourceState starting(uint32_t seed) {
		SourceState state{};
		for (uint32_t lane = 0; lane < 8; lane++) {
			state.exciter.noise[lane] = ((seed + lane) * 0x9E3779B9u) | 1u; // odd, for the full period
		}
		state.resonator.quiet = true;
		return state;
	}

	/// Strike or pluck again (a note on). A resonator still ringing goes on ringing
	void retrigger() {
		exciter.position = 0;
		resonator.quiet = false;
		resonator.struck = 0.f;
	}
};

} // namespace deluge::dsp::fixed::physical
