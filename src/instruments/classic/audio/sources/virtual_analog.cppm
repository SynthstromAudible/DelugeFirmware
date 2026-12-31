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

export module deluge.instruments.classic.audio.sources:virtual_analog;

import std.compat;
import deluge.dsp.core;
import deluge.instruments.classic.audio.backend;
import :oscillator;
import :va_shapes;

export namespace deluge::instruments::classic::audio::sources {

/// @brief The virtual-analog source: the classic non-sampled waves (Sine/Triangle/Square/AnalogSquare/Saw/AnalogSaw2).
/// It holds the active wave (a @ref va::Shape, which owns its phase) in a `std::variant`, chosen once at construction,
/// and dispatches per block with `std::visit`. The crude or band-limited choice, pulse-width-as-sync, the retrigger
/// and analog-saw tweaks, hard sync, scale, VCA and the phase's advance all live inside each shape.
///
/// @note Per the L1 reframe this is a **source component**, not a swappable engine — see
/// `docs/dev/synth_l1_engine_architecture.md`. The `*Engine` name predates that doc; the rename rides the
/// engine-forming slices.
class VirtualAnalogSource : public OscillatorSource {
public:
	/// @param wave the VA wave to render — selects the variant alternative.
	/// @param seed the engine's phase state, seeded with the block's render phase + increment (UQ0.32).
	VirtualAnalogSource(va::Wave wave, deluge::dsp::Phasor seed);

	/// The engine's current oscillator phase. Persists across blocks — Voice reads it to seed osc-sync from the
	/// master and to advance a skipped source.
	[[nodiscard]] constexpr dsp::UQ<32> phase() const {
		return std::visit([](const auto& shape) { return shape.phase(); }, shape_);
	}

	/// The current phase increment. The *original* note pitch — pulse waves rewrite a local render rate per block
	/// but never touch this.
	[[nodiscard]] constexpr dsp::UQ<32> increment() const {
		return std::visit([](const auto& shape) { return shape.increment(); }, shape_);
	}

	/// Set the per-block pitch. Voice calls this each block before @ref render_block (pitch modulation).
	constexpr void set_increment(dsp::UQ<32> increment) {
		std::visit([&](auto& shape) { shape.set_increment(increment); }, shape_);
	}

	[[nodiscard]] std::optional<dsp::UQ<32>> current_phase() const override;
	void advance_phase(dsp::UQ<32> delta) override;

	/// Jump the phase (e.g. a skipped source still advances, or an external reseed). Leaves the increment.
	constexpr void seek(dsp::UQ<32> phase) {
		std::visit([&](auto& shape) { shape.seek(phase); }, shape_);
	}

	/// Renders one block into @p output, VCA per @p controls; the shape advances its phase by the block (a real
	/// hard-sync block leaves it where the sync put it). Defined in the tier's ARM unit, as are this class's other
	/// render members: the drawing data renders a cycle through them from the Thumb glue, and an inline body there
	/// would give the link a Thumb copy to keep.
	void render_block(const backend::BlockControls& controls, std::span<dsp::Q<31>> output,
	                  std::span<dsp::Q<31>> scratch);

	/// Render one block into @p output (sets the per-block pitch first), VCA per @p controls. The public
	/// block-render API used by @ref RingModEngine (raw render) and by @ref renderOscBlock. The engine owns its
	/// phase across blocks.
	void render_into(const backend::BlockControls& controls, dsp::UQ<32> phase_increment, std::span<dsp::Q<31>> output,
	                 std::span<dsp::Q<31>> scratch);

protected:
	void render_osc_block(const backend::BlockControls& controls, const backend::SourceBlock& block,
	                      std::span<dsp::Q<31>> out) override;

private:
	using Shape =
	    std::variant<va::Shape<va::Wave::Sine>, va::Shape<va::Wave::Triangle>, va::Shape<va::Wave::Square>,
		             va::Shape<va::Wave::Saw>, va::Shape<va::Wave::AnalogSaw>, va::Shape<va::Wave::AnalogSquare>>;

	/// Build the variant alternative for @p wave (the one note-on dispatch; replaces the per-block megaswitch).
	static Shape make_shape(va::Wave wave, deluge::dsp::Phasor seed);

	Shape shape_;
};

} // namespace deluge::instruments::classic::audio::sources
