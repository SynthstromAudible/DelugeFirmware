/*
 * Copyright © 2017-2023 Synthstrom Audible Limited, 2025 Mark Adams, 2026 Synthstrom Audible Limited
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
/// @brief The virtual-analog waves as the classic sources render them: one component per wave, each owning its phase
/// (a @ref deluge::dsp::Phasor) and rendering a block from the block's @ref backend::BlockControls.
///
/// The waves split two ways: the plain band-limited ones (Sine, AnalogSaw, AnalogSquare) and the crude-or-band-limited
/// ones (Saw, Square, Triangle), which take the cheap aliasing render at a low pitch or a dire CPU. A pulse width turns
/// the square into the perfect pulse (two ring-modulated squares) and every other wave into pulse-width-as-sync: the
/// render phase is rewritten to a faster rate and hard-synced to the wave's own phase, so one pulse is two ramps
/// stitched at the width.
///
/// Formats: a phase or an increment is UQ0.32 (one cycle is 2^32, wrapping); a pulse width is Q0.31 two's complement
/// (its sign picks the square's duty side, its magnitude the pulse-as-sync rate); samples are Q0.31.

export module deluge.instruments.classic.audio.sources:va_shapes;

import std.compat;
import deluge.dsp.core;
import deluge.instruments.classic.audio.backend;
import deluge.instruments.classic.types;

export namespace deluge::instruments::classic::audio::sources::va {

/// @brief The virtual-analog wave set, closed: a switch over it is exhaustive (`-Wswitch`). `OscType` is open
/// (Supersaw, Wavetable, Sample, Dx7 and the inputs never reach these waves); @ref wave_for maps one to the other.
enum class Wave : uint8_t { Sine, Triangle, Square, Saw, AnalogSaw, AnalogSquare };

/// @brief The wave @p type renders.
/// @return The wave for the six virtual-analog types; none for any other.
[[nodiscard]] std::optional<Wave> wave_for(types::OscType type);

/// @brief The phase at which @p type's wave crosses zero rising.
/// @return UQ0.32: a quarter cycle for the triangle; 0 for every other type, the non-VA ones included.
[[nodiscard]] dsp::UQ<32> zero_crossing_phase(types::OscType type);

/// @brief Pulse-width-as-sync's multiply rewrite: the self-sync master's phase and increment scaled up so that one
/// rewritten cycle spans the pulse width.
/// @param pulse_width Q0.31; its magnitude is used, saturating, so -1.0 reads as 1 - 2^-31.
/// @param master The self-sync master's phase and increment, UQ0.32.
/// @return The render phase (before a retrigger is added) and increment, UQ0.32.
[[nodiscard]] dsp::Phasor multiply_pulse_rewrite(dsp::Q<31> pulse_width, dsp::Phasor master);

/// @brief One virtual-analog wave: its phase, persisting across blocks, and its block render.
/// @details @ref render_block is specialised per wave in the render tier's unit.
/// @tparam W The wave.
template <Wave W>
class Shape {
public:
	/// @param seed The phase and the increment to start from, UQ0.32.
	constexpr explicit Shape(dsp::Phasor seed) : phasor_{seed} {}
	/// @brief The phase the next block starts at, UQ0.32.
	[[nodiscard]] constexpr dsp::UQ<32> phase() const { return phasor_.phase(); }
	/// @brief The increment per sample, UQ0.32: the note's pitch, never a pulse-as-sync rewrite of it.
	[[nodiscard]] constexpr dsp::UQ<32> increment() const { return phasor_.increment(); }
	/// @brief Sets the next block's pitch, UQ0.32; keeps the phase.
	constexpr void set_increment(dsp::UQ<32> increment) { phasor_.set_increment(increment); }
	/// @brief Moves the phase, UQ0.32; keeps the increment.
	constexpr void seek(dsp::UQ<32> phase) { phasor_.seek(phase); }

	/// @brief Renders one block of `output.size()` samples.
	/// @details With `controls.apply_amplitude` the wave goes through its VCA (the ramp `controls.amplitude`) and is
	/// added to @p output; without, @p output is the standalone wave. Afterwards the phase is where the next block
	/// starts: on a block with a real sync (`controls.sync`), where the synced oscillator left it; otherwise the start
	/// advanced by the block at @ref increment. A pulse width's self-sync never moves it.
	/// @param controls The block's controls.
	/// @param output The block, Q0.31.
	/// @param scratch As long as @p output; its contents are overwritten.
	void render_block(const backend::BlockControls& controls, std::span<dsp::Q<31>> output,
	                  std::span<dsp::Q<31>> scratch);

private:
	dsp::Phasor phasor_;
};

} // namespace deluge::instruments::classic::audio::sources::va

namespace deluge::instruments::classic::audio::sources::va {

/// One band-limited band covers every pitch: no aliasing, no fallback.
template <>
void Shape<Wave::Sine>::render_block(const backend::BlockControls& controls, std::span<dsp::Q<31>> output,
                                     std::span<dsp::Q<31>> scratch);
/// Crude (half scale into a doubled VCA) below about 711 Hz or at a dire CPU; else band-limited.
template <>
void Shape<Wave::Triangle>::render_block(const backend::BlockControls& controls, std::span<dsp::Q<31>> output,
                                         std::span<dsp::Q<31>> scratch);
/// Crude near the dire-CPU band threshold; the perfect pulse when a width is set; else band-limited.
template <>
void Shape<Wave::Square>::render_block(const backend::BlockControls& controls, std::span<dsp::Q<31>> output,
                                       std::span<dsp::Q<31>> scratch);
/// Crude (the phase ramp) near the dire-CPU band threshold; else band-limited.
template <>
void Shape<Wave::Saw>::render_block(const backend::BlockControls& controls, std::span<dsp::Q<31>> output,
                                    std::span<dsp::Q<31>> scratch);
/// Band-limited; from band 8 near the dire-CPU threshold, the crude digital saw (which takes the digital saw's
/// self-sync tweak but not its retrigger tweak).
template <>
void Shape<Wave::AnalogSaw>::render_block(const backend::BlockControls& controls, std::span<dsp::Q<31>> output,
                                          std::span<dsp::Q<31>> scratch);
/// Band-limited; its pulse-as-sync divides the master's phase by the width rather than multiplying.
template <>
void Shape<Wave::AnalogSquare>::render_block(const backend::BlockControls& controls, std::span<dsp::Q<31>> output,
                                             std::span<dsp::Q<31>> scratch);

} // namespace deluge::instruments::classic::audio::sources::va
