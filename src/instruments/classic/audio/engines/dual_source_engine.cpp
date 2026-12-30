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

#include "instruments/classic/audio/engines/dual_source_engine.h"

import deluge.instruments.classic.audio.controls;
import deluge.instruments.classic.audio.backend;
import deluge.instruments.classic.audio.sources;
#include "instruments/classic/audio/voice/sound_config.h" // IWYU pragma: keep — B::SoundConfig, which the engine contract's blocks name
#include "instruments/classic/audio/voice/unison_part.h"
#include "instruments/classic/audio/voice/voice_inputs.h"
import std.compat;
import deluge.dsp.core;
import deluge.base.contract;
import deluge.dsp.fixed.vca;
import deluge.base.numeric.divide;
import deluge.synth.source;
import deluge.instruments.classic.types;

namespace deluge::synth {

bool DualSourceEngine::render_noise(const instruments::classic::audio::backend::EngineBlock& block, int32_t channels) {
	dsp::Q<31>* const osc_buffer = block.osc_buffer;
	const instruments::classic::audio::controls::DualSourceControls& c = block.dual();
	// Rendered once for every unison part rather than for each: more unison parts turn the oscillators down
	if (c.noise_volume != dsp::Q<31>{}) [[unlikely]] {
		// >>1 rather than >>2: noise was too loud with a filter on in V2.0.x, and is kept as loud since
		using dsp::Q;
		Q<31> n = halve_floor(c.noise_volume);
		if (block.values->has_filters) {
			// Times the filters' Q28 gain (2^28 unity), Q27, back at Q31. It cannot wrap: the noise volume is at most
			// 2147385344 and the gain at most 322500000 (a 12 or 24 dB ladder at full resonance, one unison part), so
			// the Q27 product peaks at 80621309, 0.60 of the 2^27 its move would wrap at.
			const Q<27> product = mul(n, c.filter_gain);
			deluge::contract::audit(product < Q<27>::one() && product >= dsp::q<27>(-1.0));
			n = as_wrap<Q<31>>(product);
		}

		// The same limit as the oscillators'
		const Q<31> noise_amplitude = scale_shr_floor<2>(clamp_high(n, scale_shr_floor<3>(Q<31>::max())));

		dsp::Q<31> const* const noise_end = osc_buffer + (block.num_samples * channels);
		dsp::Q<31>* __restrict__ this_sample = osc_buffer;
		do {
			// The noise word times the amplitude, the high word: its word is the sample
			*this_sample = dsp::reinterpret_bits<Q<31>>(
			    mul(Q<31>::from_raw(static_cast<int32_t>(block.noise->next())), noise_amplitude));
			this_sample++;
		} while (this_sample != noise_end);
		return true;
	}
	std::fill_n(osc_buffer, channels * block.num_samples, dsp::Q<31>{});
	return false;
}

std::array<dsp::UQ<32>, instruments::classic::types::kMaxNumVoicesUnison>
DualSourceEngine::capture_sync(const instruments::classic::audio::backend::EngineBlock& block) {
	std::array<dsp::UQ<32>, instruments::classic::types::kMaxNumVoicesUnison> phases{};
	for (int32_t u = 0; u < block.config->voicing.unison.count; u++) {
		phases[u] = block.parts[u].slots[0].current_osc_phase();
	}
	return phases;
}

std::array<int32_t, instruments::classic::types::kNumSources>
DualSourceEngine::wave_index_increments(const instruments::classic::audio::backend::EngineBlock& block) {
	std::array<int32_t, instruments::classic::types::kNumSources> increments{};
	for (int32_t s = 0; s < instruments::classic::types::kNumSources; s++) {
		increments[s] = base::numeric::divide_by_small(
		    static_cast<int32_t>(block.dual().wave_index[s] - block.levels->wave_indexes_last_time[s]),
		    block.num_samples);
	}
	return increments;
}

void DualSourceEngine::store_levels(
    const instruments::classic::audio::backend::EngineBlock& block,
    const std::array<dsp::Q<31>, instruments::classic::types::kNumSources>* amplitudes) {
	for (int32_t s = 0; s < instruments::classic::types::kNumSources; s++) {
		if (amplitudes != nullptr) {
			block.levels->amplitudes_last_time[s] = (*amplitudes)[s];
		}
		block.levels->wave_indexes_last_time[s] = block.dual().wave_index[s];
	}
}

void DualSourceEngine::release(std::span<UnisonPart> parts, const ReleaseInfo& info, int32_t priority_rating) {
	for (int32_t s = 0; s < instruments::classic::types::kNumSources; s++) {
		for (int32_t u = 0; u < info.num_unison; u++) {
			parts[u].slots[s].release(info.osc_types[s], {.priority_rating = priority_rating});
		}
	}
}

bool DualSourceEngine::all_parts_inactive(const instruments::classic::audio::backend::EngineBlock& block) {
	const instruments::classic::audio::backend::BlockValues& cfg = *block.values;
	if (cfg.noise_volume_contains_something) {
		return false; // noise keeps the voice sounding
	}
	for (int32_t s = 0; s < instruments::classic::types::kNumSources; s++) {
		if (!cfg.source_ever_active[s]) {
			continue;
		}
		for (int32_t u = 0; u < block.config->voicing.unison.count; u++) {
			if (block.parts[u].slots[s].active) {
				return false;
			}
		}
	}
	return true;
}

// Each unison part renders and applies its own amplitude, though it is the same for every part: each part then adds
// straight onto the voice's buffer, which is cleared once. Applying the amplitude to the parts' sum would need a
// buffer per source to clear, sum into and copy out of, and an osc-synced wave already applies its amplitude only as
// it adds onto the buffer, once its render has finished rewriting its own.
bool DualSourceEngine::render_source(const instruments::classic::audio::backend::EngineBlock& block, int32_t s,
                                     bool stereo_buffer, dsp::Q<31> source_amplitude, dsp::Q<31> amplitude_increment,
                                     bool do_osc_sync, const dsp::UQ<32>* sync_pos, const dsp::UQ<32>* sync_increments,
                                     std::span<dsp::UQ<32>> increments_out, bool advance_only,
                                     int32_t wave_index_increment) {
	bool unison_part_became_inactive = false;

	for (int32_t u = 0; u < block.config->voicing.unison.count; u++) {
		instruments::classic::audio::sources::SourceSlot& slot = block.parts[u].slots[s];

		// Samples may become inactive
		if (!slot.active) {
			continue;
		}

		// The overall pitch adjust, then this source's
		dsp::UQ<32> phase_increment = slot.phase_increment_stored_value;
		if (!instruments::classic::audio::controls::adjust_pitch(phase_increment, block.dual().overall_pitch_adjust)
		    || !instruments::classic::audio::controls::adjust_pitch(phase_increment, block.dual().pitch_adjust[s])) {
			// Too high to render
			if (!increments_out.empty()) {
				increments_out[u] = dsp::UQ<32>{};
			}
			continue;
		}

		if (!increments_out.empty()) {
			increments_out[u] = phase_increment;

			if (advance_only) {
				// A skipped osc-sync master still advances its phase
				slot.advance_osc_phase(dsp::advanced(dsp::UQ<32>{}, phase_increment, block.num_samples));
				continue;
			}
		}

		const bool stereo_unison =
		    (block.config->voicing.unison_spread != 0u) && block.config->voicing.unison.count > 1 && stereo_buffer;
		const dsp::fixed::PanAmplitudes unison_pan_amplitudes =
		    dsp::fixed::pan_amplitudes(stereo_unison ? block.config->voicing.unison.pans[u] : dsp::Q<31>{});

		const SourceRenderResult result =
		    render_part(block, u, s, stereo_buffer, source_amplitude, amplitude_increment, phase_increment, do_osc_sync,
			            sync_pos, sync_increments, wave_index_increment, stereo_unison, unison_pan_amplitudes.left,
			            unison_pan_amplitudes.right);
		if (result == SourceRenderResult::Unassign) {
			unison_part_became_inactive = true;
			slot.unassign(false);
		}
	}
	return unison_part_became_inactive;
}

SourceRenderResult DualSourceEngine::render_part(const instruments::classic::audio::backend::EngineBlock& block,
                                                 int32_t u, int32_t s, bool stereo_buffer, dsp::Q<31> source_amplitude,
                                                 dsp::Q<31> amplitude_increment, dsp::UQ<32> phase_increment,
                                                 bool do_osc_sync, const dsp::UQ<32>* sync_pos,
                                                 const dsp::UQ<32>* sync_increments, int32_t wave_index_increment,
                                                 bool stereo_unison, dsp::Q<30> amplitude_l, dsp::Q<30> amplitude_r) {
	const instruments::classic::audio::backend::BlockValues& cfg = *block.values;
	const instruments::classic::audio::controls::DualSourceControls& c = block.dual();
	instruments::classic::audio::sources::SourceSlot& slot = block.parts[u].slots[s];

	const uint32_t osc_retrigger_phase = block.config->engine.osc_retrigger_phase[s]; // needed even without osc sync
	const dsp::UQ<32> sync_pos_this_unison = do_osc_sync ? sync_pos[u] : dsp::UQ<32>{};
	const dsp::UQ<32> sync_increment_this_unison = do_osc_sync ? sync_increments[u] : dsp::UQ<32>{};
	const uint32_t pulse_width = instruments::classic::audio::controls::pulse_width_from(c.phase_width[s]);

	std::optional<instruments::classic::audio::backend::SyncMaster> sync;
	if (do_osc_sync) {
		sync = instruments::classic::audio::backend::SyncMaster{.phase = sync_pos_this_unison,
		                                                        .increment = sync_increment_this_unison};
	}
	const instruments::classic::audio::backend::SourceBlock source_block{
	    .osc_buffer = block.osc_buffer,
	    .num_samples = block.num_samples,
	    .stereo_buffer = stereo_buffer,
	    .stereo_unison = stereo_unison,
	    .amplitude_l = amplitude_l,
	    .amplitude_r = amplitude_r,
	    .source_amplitude = source_amplitude,
	    .amplitude_increment = amplitude_increment,
	    .phase_increment = phase_increment,
	    .sync = sync,
	    .controls = instruments::classic::audio::controls::make_block_controls(
	        source_amplitude, amplitude_increment, pulse_width, /*apply_amplitude=*/true, do_osc_sync,
	        sync_pos_this_unison, sync_increment_this_unison, osc_retrigger_phase, cfg.cpu_direness),
	    .stereo_scratch = block.stereo_scratch,
	    .sync_scratch = block.sync_scratch.data(),
	    .noise = block.noise,
	    .wavetable =
	        {
	            .data = block.voice_block->wave_tables[s],
	            .index_last = static_cast<int32_t>(block.levels->wave_indexes_last_time[s]),
	            .index_increment = wave_index_increment,
	        },
	    .sample =
	        {
	            .porta_envelope_pos = c.porta_envelope_pos,
	            .priority_rating = c.priority_rating,
	            .phase_increment_stored_value = slot.phase_increment_stored_value,
	            .pitch_mod_disallows_cache = c.pitch_mod_disallows_cache[s],
	        },
	    .input =
	        {
	            .interpolation_buffer_size = instruments::classic::audio::backend::interpolation_buffer_size(
	                // the buffer size reads the increment's word, as a signed sample step
	                block.config->sources[s].interpolation_mode, static_cast<int32_t>(phase_increment.raw()),
	                cfg.cpu_direness),
	        },
	};

	// A port-backed source by the sound's current type, else the oscillator the note built. A slot holding none (a
	// mode change under a live voice) renders nothing this block.
	instruments::classic::audio::backend::Source* component = slot.source_for(block.config->sources[s].osc_type);
	if (component == nullptr) [[unlikely]] {
		return SourceRenderResult::Skip;
	}
	return component->render(source_block);
}

} // namespace deluge::synth
