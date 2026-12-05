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

#include "dsp/core/sample.h"
#include "dsp/float/osc/saw_bands.h"
#include "dsp/float/wavetable/table.h"
#include "dsp/float/wavetable/table_builder.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

/// @file
/// @brief The built-in wavetables: tables generated from spectra rather than read from a file, named by
/// `builtin:<name>` paths. Each recipe gives a frame's harmonic amplitudes; build_builtin synthesises the source cycles
/// from them and runs the table builder over them, as for a file.
namespace deluge::dsp::fp::wavetable {

/// @brief The built-in tables.
enum class Builtin : uint8_t {
	HARMONIC_SCAN, ///< `builtin:harmonic-scan`: a fundamental and one partial swept up harmonics 1 … 24.
	VOWELS,        ///< `builtin:vowels`: A–E–I–O–U, fixed formants placed for each band's pitch.
	SINE_SAW,      ///< `builtin:sine-saw`: a sine growing harmonics into a saw.
	DRAWBARS,      ///< `builtin:drawbars`: organ drawbar registrations, mellow to bright.
};

/// @brief A parsed built-in path.
struct BuiltinRequest {
	Builtin which = Builtin::HARMONIC_SCAN; ///< The table.
	uint32_t rate_hz = 0;                   ///< The read rate the path names (`@<rate>`), 0 when it names none.
};

/// @brief The amplitudes one frame's spectrum holds: index h is harmonic h (0, DC, always 0).
inline constexpr std::size_t kBuiltinHarmonics = 1024;
/// @brief A built-in's source cycle length.
inline constexpr int32_t kBuiltinCycle = 2048;

/// @return `builtin:<name>[@<rate>]` as a request; nullopt for any other path, an unknown name, or a rate that is
/// empty, zero or not all digits.
[[nodiscard]] std::optional<BuiltinRequest> parse_builtin(std::string_view path);

/// @return Whether @p b 's table depends on the read rate (Vowels: its formants sit at fixed frequencies).
[[nodiscard]] constexpr bool rate_dependent(Builtin b) {
	return b == Builtin::VOWELS;
}

/// @return @p b 's source cycles: 32 for Harmonic scan and Vowels, 16 for Sine → Saw and Drawbars.
[[nodiscard]] constexpr uint32_t builtin_cycles(Builtin b) {
	return (b == Builtin::HARMONIC_SCAN || b == Builtin::VOWELS) ? 32 : 16;
}

/// @return Band @p band 's centre pitch in Hz for reads at @p rate_hz: the geometric middle of the increments
/// saw_band_for maps to the band (2^(b − 12) … 2^(b − 11)), times the rate.
[[nodiscard]] f32 band_centre_hz(std::size_t band, f32 rate_hz);

/// @brief Writes frame @p frame 's harmonic amplitudes (sine phase) of @p b into @p amplitudes; @p f0_hz is the pitch
/// Vowels places its formants for (the rest ignore it).
void builtin_spectrum(Builtin b, uint32_t frame, f32 f0_hz, std::span<f32, kBuiltinHarmonics> amplitudes);

/// @brief Builds @p b as @p kind into @p table (table_samples(frames_for(kind, builtin_cycles(b))) samples) and
/// @p gains.
/// @details Vowels builds once per band, each with its formants placed for band_centre_hz(band, @p rate_hz), into
/// @p band_scratch (a table's samples), and keeps band b of build b with that build's gain; the others build once
/// and leave @p band_scratch unused.
/// @param scratch The builder's buffers, scratch_sizes({kBuiltinCycle, builtin_cycles(b)}, kind).
/// @param transforms The builder's transforms (the synthesis uses magnitude 11 too).
[[nodiscard]] BuildError build_builtin(Builtin b, Kind kind, f32 rate_hz, std::span<int16_t> table,
                                       std::span<f32, kSawBands> gains, std::span<int16_t> band_scratch,
                                       Scratch scratch, TransformFor transforms);

} // namespace deluge::dsp::fp::wavetable
