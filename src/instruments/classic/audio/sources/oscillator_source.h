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

import deluge.instruments.classic.audio.backend;
import std.compat;
import deluge.dsp.core;
import deluge.synth.source;

namespace deluge::synth {

/// @brief Shared base for the oscillator-family @ref Source%s (virtual-analog, wavetable). Both render a mono block
/// (VCA applied per @ref BlockControls) into a work buffer and pan-fold it into the voice's stereo buffer, with the
/// same osc-sync freq-too-high SKIP. The *only* per-engine difference — setting the engine's per-block inputs and
/// running the block render — is the @ref renderOscBlock hook each concrete engine implements.
class OscillatorSource : public instruments::classic::audio::backend::Source {
public:
	SourceRenderResult render(const instruments::classic::audio::backend::SourceBlock& block) final {
		// Osc sync with the master too high to render: skip this unison part without unassigning.
		if (block.sync.has_value() && block.sync->increment == dsp::UQ<32>{}) {
			return SourceRenderResult::Skip;
		}

		// Stereo voices render mono into a scratch buffer, then pan-fold; mono renders straight into oscBuffer.
		const auto num_samples = static_cast<size_t>(block.num_samples);
		std::span<dsp::Q<31>> render_buffer{block.osc_buffer, num_samples};
		if (block.stereo_buffer) {
			render_buffer = block.stereo_scratch.first(num_samples);
			std::ranges::fill(render_buffer, dsp::Q<31>{});
		}

		render_osc_block(block.controls, block, render_buffer);

		if (block.stereo_buffer) {
			for (int32_t i = 0; i < block.num_samples; i++) {
				instruments::classic::audio::backend::add_panned(&block.osc_buffer[i << 1], render_buffer[i],
				                                                 block.amplitude_l, block.amplitude_r);
			}
		}
		return SourceRenderResult::Active;
	}

protected:
	/// Set the engine's per-block inputs (pitch — and, for the wavetable, its table + morph index) and render the
	/// mono block into @p out. The oscillator hard-sync work buffer is @c block.sync_scratch.
	virtual void render_osc_block(const instruments::classic::audio::backend::BlockControls& controls,
	                              const instruments::classic::audio::backend::SourceBlock& block,
	                              std::span<dsp::Q<31>> out) = 0;
};

} // namespace deluge::synth
