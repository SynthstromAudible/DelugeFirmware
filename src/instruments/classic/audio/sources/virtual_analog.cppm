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

module;

#include "instruments/classic/audio/sources/va/va_shapes.h" // the shape vocabulary + va_shape::Wave

export module deluge.instruments.classic.audio.sources:virtual_analog;

import std.compat;
import deluge.dsp.core;
import deluge.instruments.classic.audio.backend;
import :oscillator;

export namespace deluge::instruments::classic::audio::sources {

/// @brief The virtual-analog source engine: the classic non-sampled waves (Sine/Triangle/Square/AnalogSquare/
/// Saw/AnalogSaw2). It holds the **active shape** (a properly-encapsulated stateful oscillator that owns its
/// phase — see @ref va_shape) in a `std::variant`, chosen once at construction from the OscType, and dispatches
/// per block with `std::visit`. The wave is fixed for the note's life, so there is no per-block `switch`; the
/// crude↔band-limited choice, pulse-width-as-sync, the retrigger/analog-saw-downgrade tweaks, hard sync, scale
/// and VCA all live inside each shape — the engine owns its full per-block render derivation.
///
/// The source slot (`instruments/classic/audio/sources/slot.cpp`) hands the engine the *original* (unrewritten)
/// phase + increment and the *raw* @ref BlockControls, and reads @ref phase() back only to persist a real hard-sync's
/// advanced phase. (The engine is currently rebuilt per block by that adapter; making it persistent in Voice is
/// the following stage.)
///
/// @note Per the L1 reframe this is a **source component**, not a swappable engine — see
/// `docs/dev/synth_l1_engine_architecture.md`. The `*Engine` name predates that doc; the rename rides the
/// engine-forming slices.
class VirtualAnalogSource : public OscillatorSource {
public:
	/// @param wave the VA wave to render — selects the variant alternative.
	/// @param seed the engine's phase state, seeded with the block's render phase + increment (UQ0.32).
	VirtualAnalogSource(synth::va_shape::Wave wave, deluge::dsp::Phasor seed);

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

	[[nodiscard]] constexpr std::optional<dsp::UQ<32>> current_phase() const override { return phase(); }
	constexpr void advance_phase(dsp::UQ<32> delta) override { seek(add_wrap(phase(), delta)); }

	/// Jump the phase (e.g. a skipped source still advances, or an external reseed). Leaves the increment.
	constexpr void seek(dsp::UQ<32> phase) {
		std::visit([&](auto& shape) { shape.seek(phase); }, shape_);
	}

	constexpr void render_block(const backend::BlockControls& controls, std::span<dsp::Q<31>> output,
	                            std::span<dsp::Q<31>> scratch) {
		// The engine owns its phase across blocks. The shape advances/seeks its phasor only meaningfully on a real
		// hard-sync block (where it lands on the synced phase); otherwise we advance the original-domain phase by
		// the block length here — exactly the legacy "phase += increment * numSamples, real-sync overrides" rule.
		const dsp::UQ<32> start = phase();
		const dsp::UQ<32> inc = increment();
		std::visit([&](auto& shape) { shape.render_block(controls, output, scratch); }, shape_);
		if (!controls.sync) {
			seek(dsp::advanced(start, inc, static_cast<uint32_t>(output.size())));
		}
	}

	/// Render one block into @p output (sets the per-block pitch first), VCA per @p controls. The public
	/// block-render API used by @ref RingModEngine (raw render) and by @ref renderOscBlock. The engine owns its
	/// phase across blocks.
	constexpr void render_into(const backend::BlockControls& controls, dsp::UQ<32> phase_increment,
	                           std::span<dsp::Q<31>> output, std::span<dsp::Q<31>> scratch) {
		set_increment(phase_increment);
		render_block(controls, output, scratch);
	}

protected:
	constexpr void render_osc_block(const backend::BlockControls& controls, const backend::SourceBlock& block,
	                                std::span<dsp::Q<31>> out) override {
		render_into(controls, block.phase_increment, out,
		            std::span<dsp::Q<31>>{block.sync_scratch, static_cast<size_t>(block.num_samples)});
	}

private:
	using Shape = std::variant<synth::va_shape::Sine, synth::va_shape::Triangle, synth::va_shape::Square,
	                           synth::va_shape::Saw, synth::va_shape::AnalogSaw, synth::va_shape::AnalogSquare>;

	/// Build the variant alternative for @p wave (the one note-on dispatch; replaces the per-block megaswitch).
	static Shape make_shape(synth::va_shape::Wave wave, deluge::dsp::Phasor seed);

	Shape shape_;
};

} // namespace deluge::instruments::classic::audio::sources
