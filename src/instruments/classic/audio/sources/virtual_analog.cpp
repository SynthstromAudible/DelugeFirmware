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

module deluge.instruments.classic.audio.sources;

import deluge.dsp.core;

namespace deluge::instruments::classic::audio::sources {

// The wave is chosen once, at construction: the switch is exhaustive over the closed va::Wave, so -Wswitch flags a
// wave that is not handled.
VirtualAnalogSource::Shape VirtualAnalogSource::make_shape(va::Wave wave, deluge::dsp::Phasor seed) {
	switch (wave) {
	case va::Wave::Sine:
		return va::Shape<va::Wave::Sine>{seed};
	case va::Wave::Triangle:
		return va::Shape<va::Wave::Triangle>{seed};
	case va::Wave::Square:
		return va::Shape<va::Wave::Square>{seed};
	case va::Wave::Saw:
		return va::Shape<va::Wave::Saw>{seed};
	case va::Wave::AnalogSaw:
		return va::Shape<va::Wave::AnalogSaw>{seed};
	case va::Wave::AnalogSquare:
		return va::Shape<va::Wave::AnalogSquare>{seed};
	}
	return va::Shape<va::Wave::Sine>{seed}; // unreachable: the switch above is exhaustive
}

VirtualAnalogSource::VirtualAnalogSource(va::Wave wave, deluge::dsp::Phasor seed) : shape_{make_shape(wave, seed)} {
}

std::optional<dsp::UQ<32>> VirtualAnalogSource::current_phase() const {
	return phase();
}

void VirtualAnalogSource::advance_phase(dsp::UQ<32> delta) {
	seek(add_wrap(phase(), delta));
}

void VirtualAnalogSource::render_block(const backend::BlockControls& controls, std::span<dsp::Q<31>> output,
                                       std::span<dsp::Q<31>> scratch) {
	std::visit([&](auto& shape) { shape.render_block(controls, output, scratch); }, shape_);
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
