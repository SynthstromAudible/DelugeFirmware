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

#include "instruments/classic/audio/sources/va/va_shapes.h"

module deluge.instruments.classic.audio.sources;

import deluge.dsp.core;

namespace deluge::instruments::classic::audio::sources {

// The one note-on dispatch: build the variant alternative for the wave (replaces the legacy per-block OscType
// megaswitch). Rendering + the per-block crude/BL/pulse/sync choice all live inside the shape. The switch is
// exhaustive over the closed va_shape::Wave — no default, so -Wswitch flags any future wave that isn't handled.
VirtualAnalogSource::Shape VirtualAnalogSource::make_shape(synth::va_shape::Wave wave, deluge::dsp::Phasor seed) {
	switch (wave) {
	case synth::va_shape::Wave::Sine:
		return synth::va_shape::Sine{seed};
	case synth::va_shape::Wave::Triangle:
		return synth::va_shape::Triangle{seed};
	case synth::va_shape::Wave::Square:
		return synth::va_shape::Square{seed};
	case synth::va_shape::Wave::Saw:
		return synth::va_shape::Saw{seed};
	case synth::va_shape::Wave::AnalogSaw:
		return synth::va_shape::AnalogSaw{seed};
	case synth::va_shape::Wave::AnalogSquare:
		return synth::va_shape::AnalogSquare{seed};
	}
	return synth::va_shape::Sine{seed}; // unreachable: Wave is closed (the switch above is exhaustive).
}

VirtualAnalogSource::VirtualAnalogSource(synth::va_shape::Wave wave, deluge::dsp::Phasor seed)
    : shape_{make_shape(wave, seed)} {
}

std::optional<dsp::UQ<32>> VirtualAnalogSource::current_phase() const {
	return phase();
}

void VirtualAnalogSource::advance_phase(dsp::UQ<32> delta) {
	seek(add_wrap(phase(), delta));
}

void VirtualAnalogSource::render_block(const backend::BlockControls& controls, std::span<dsp::Q<31>> output,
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

void VirtualAnalogSource::render_into(const backend::BlockControls& controls, dsp::UQ<32> phase_increment,
                                      std::span<dsp::Q<31>> output, std::span<dsp::Q<31>> scratch) {
	set_increment(phase_increment);
	render_block(controls, output, scratch);
}

void VirtualAnalogSource::render_osc_block(const backend::BlockControls& controls, const backend::SourceBlock& block,
                                           std::span<dsp::Q<31>> out) {
	render_into(controls, block.phase_increment, out,
	            std::span<dsp::Q<31>>{block.sync_scratch, static_cast<size_t>(block.num_samples)});
}

} // namespace deluge::instruments::classic::audio::sources
