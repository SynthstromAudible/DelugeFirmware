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

export module deluge.instruments.classic.audio.controls:pitch;

import std.compat;
import deluge.dsp.core;
import deluge.dsp.fixed.pitch;
import deluge.dsp.fixed.tables;

export namespace deluge::instruments::classic::audio::controls {

/// @brief A count of semitones as its octave and the semitone within it.
struct OctaveSplit {
	int32_t octave;   ///< The octave, rounded down: −1 holds −12 to −1
	int32_t semitone; ///< The semitone within the octave, 0 to 11
};

/// @brief @p semitones split into its octave (rounded down) and the semitone within it, exact from −240 up.
/// @details The count is lifted by 240 (20 octaves) into an unsigned 16-bit word, so the divisions by 12 are unsigned
/// ones by a constant (a multiply), and a negative count rounds down, not towards zero.
[[nodiscard]] constexpr OctaveSplit split_octave(int32_t semitones) {
	const auto lifted = static_cast<uint16_t>(semitones + 240);
	return {.octave = (lifted / 12) - 20, .semitone = lifted % 12};
}

/// @brief @p phase_increment scaled by @p adjustment, a pitch factor (Q8.24: 2^24 is unison).
/// @return None when the result is too high to render (above 22.05 kHz).
[[nodiscard]] constexpr std::optional<dsp::UQ<32>> adjusted_pitch(dsp::UQ<32> phase_increment, dsp::Q<24> adjustment) {
	if (adjustment == dsp::Q<24>::one()) {
		return phase_increment;
	}
	using dsp::Q;
	// The increment's word read as signed Q0.31 (increments stay under 2^31) times the Q8.24 adjustment, rounded:
	// Q8.23, too high at 1.0 and above, else moved back to Q0.31 and its word read as the increment again
	const Q<23> output = mul_r(dsp::reinterpret_bits<Q<31>>(phase_increment), adjustment);
	if (output >= Q<23>::one()) {
		return std::nullopt;
	}
	return dsp::reinterpret_bits<dsp::UQ<32>>(as_wrap<Q<31>>(output));
}

/// @brief A wave's phase increment (UQ0.32 cycles per sample) for @p transposed_note_code, the note with every
/// transpose added, before its cents and the unison detune.
/// @return None when the note is too high to render (above 22.05 kHz).
[[nodiscard]] constexpr std::optional<dsp::UQ<32>> wave_phase_increment(int32_t transposed_note_code) {
	const OctaveSplit split = split_octave(transposed_note_code - 4); // the table's octave starts at E
	const int32_t shift_right = 10 - split.octave;                    // the table is octave 10's
	if (shift_right < 0) {
		return std::nullopt;
	}
	return scale_shr_floor(dsp::fixed::tables::top_octave_increment(split.semitone), shift_right);
}

/// @brief A unison part's increment: @p increment detuned by the part's @p detuner.
/// @tparam F The increment's format: UQ0.32 cycles for a wave or DX7, UQ8.24 of the source's own rate for a sample or
/// live input.
/// @return None when its word reaches 2^31, too high to render (above 22.05 kHz), as base increments are held under it.
template <int F>
[[nodiscard]] constexpr std::optional<dsp::UQ<F>> detuned_increment(dsp::UQ<F> increment,
                                                                    const dsp::fixed::FineTune& detuner) {
	// The word 2^31 in F
	constexpr dsp::UQ<F> kLimit =
	    dsp::uq<F>(static_cast<double>(uint64_t{1} << 31) / static_cast<double>(uint64_t{1} << F));
	const dsp::UQ<F> detuned = detuner.apply(increment);
	if (detuned >= kLimit) {
		return std::nullopt;
	}
	return detuned;
}

} // namespace deluge::instruments::classic::audio::controls
