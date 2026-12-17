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
/// A string struck or plucked along its length (string.h's comb_excitation()) keeps its excitation's last samples in
/// its own line, this far ahead of where the string writes: in the stretch the string has finished with and won't
/// write again until it gets there. Three things bound it, with a block's 128 samples (and 3 more, a vector's) written
/// ahead at once and the taps reaching a period and 3 back:
/// - the string mustn't write over a sample before it's read, kCombMaxDelay later: the string writes up to 7 past
///   where it's at, so the delay is at most kCombOffset − 8;
/// - the samples kept mustn't land where the taps are still to read: kCombOffset + period + 134 < 2048, so the comb
///   is left off past kCombMaxPeriod (below about 35 Hz);
/// - the middle of the string, a delay of half a period, wants 0.5 · period ≤ kCombMaxDelay: every position for
///   periods up to 1264, the nearer the middle the more it's held back between there and kCombMaxPeriod.
///
/// Once the comb's left off, what it kept stays in the line until the string writes over it: up to kCombOffset + 2
/// past where the string had got to at the end of the comb's last block (whose n samples it keeps four at a time). e
/// samples later the taps' furthest read, a whole period + 2 back, is a lap behind that only while the whole period
/// is under kCombClearPeriod + e, so it's held there till then (ResonatorState::since_comb): a note bent or glided
/// below 31.4 Hz just after a strike or pluck along its string gets there up to 637 samples (14 ms) late
inline constexpr uint32_t kCombOffset = 640;
inline constexpr uint32_t kCombMaxDelay = kCombOffset - 8;
inline constexpr uint32_t kCombMaxPeriod = 1272;
inline constexpr uint32_t kCombClearPeriod = kStringLength - kCombOffset - 4;
static_assert(kCombOffset + kCombMaxPeriod + 134 < kStringLength);
static_assert(kCombMaxPeriod < kCombClearPeriod); // so the comb's own periods are never held
static_assert(kCombMaxDelay % 4 == 0);            // cleared four at a time

/// Modes in a modal resonator: two vectors of four
inline constexpr size_t kNumModes = 8;

/// The warper type pad
enum class Resonator : uint8_t {
	OFF,    ///< The exciter heard as it is
	STRING, ///< A comb filter (string.h)
	BAR,    ///< Eight modes (modal.h): a free bar's to a marimba's
	BELL,   ///< Eight modes: a church bell's to a glass's
	DRUM,   ///< Eight modes: an ideal membrane's to a timpani's
};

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
	/// A string's comb (string.h's comb_excitation()) has kept every sample of its excitation since it last cleared
	/// what came before. Unset whenever a block goes by without the comb, so the next one starts from silence
	bool comb_primed;
	/// Samples the comb still has to run for after its excitation's over: its copy of the excitation comes in that
	/// long after it
	uint32_t comb_left;
	/// What the comb scales what it lets through by, for its run (part.cpp's comb_makeup())
	float comb_scale;
	/// Samples the string's written since the end of the comb's last block, up to kStringLength: its period's held
	/// below kCombClearPeriod + this, off what the comb kept (kCombOffset)
	uint32_t since_comb;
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
		state.resonator.since_comb = kStringLength; // a new line's silent: nothing kept to keep off
		return state;
	}

	/// Strike or pluck again (a note on). A resonator still ringing goes on ringing
	void retrigger() {
		exciter.position = 0;
		resonator.quiet = false;
		resonator.struck = 0.f;
		resonator.comb_primed = false;
		resonator.comb_left = 0;
	}
};

} // namespace deluge::dsp::fixed::physical
