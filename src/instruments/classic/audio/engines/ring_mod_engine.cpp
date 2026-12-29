/*
 * Copyright © 2014-2023 Synthstrom Audible Limited, 2026 Synthstrom Audible Limited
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

#include "instruments/classic/audio/engines/ring_mod_engine.h"

import deluge.instruments.classic.audio.controls;
#include "instruments/classic/audio/engines/dual_source_engine.h"
import deluge.instruments.classic.audio.backend;
#include "instruments/classic/audio/sources/source_slot.h"
#include "instruments/classic/audio/sources/supersaw/supersaw_source.h"
#include "instruments/classic/audio/sources/va/virtual_analog_source.h"
#include "instruments/classic/audio/sources/wavetable/wavetable_source.h"
#include "instruments/classic/audio/voice/sound_config.h" // IWYU pragma: keep — B::SoundConfig, which the engine contract's blocks name
import std.compat;
import deluge.dsp.core;
import deluge.dsp.fixed.vca;
import deluge.synth.engine;
import deluge.instruments.classic.types;

using namespace deluge;

namespace deluge::synth {

bool RingModEngine::note_on(const instruments::classic::audio::backend::EngineNote& note) {
	if (!mark_active(note, /*refuse_silent=*/true)) {
		return false;
	}
	calculate_phase_increments(note);
	return start_sources(note);
}

EngineRenderResult RingModEngine::render(const instruments::classic::audio::backend::EngineBlock& block) {
	const instruments::classic::audio::backend::BlockValues& cfg = *block.values;
	const instruments::classic::audio::controls::DualSourceControls& c = block.dual();
	const bool stereo_unison = c.stereo_unison;

	const std::array<int32_t, instruments::classic::types::kNumSources> wave_index_increments =
	    DualSourceEngine::wave_index_increments(block);
	std::array<dsp::UQ<32>, instruments::classic::types::kMaxNumVoicesUnison> sync_pos{};
	if (cfg.doing_osc_sync) {
		sync_pos = capture_sync(block);
	}
	render_noise(block, stereo_unison ? 2 : 1);

	render_parts(block, sync_pos, wave_index_increments);

	// The source amplitudes are not ring-mod's: it stores only the wavetable indexes
	store_levels(block, nullptr);
	// osc_buffer is always a stereo buffer when the unison is spread
	return EngineRenderResult{.did_stereo_buffer = stereo_unison};
}

void RingModEngine::render_parts(
    const instruments::classic::audio::backend::EngineBlock& block,
    const std::array<dsp::UQ<32>, instruments::classic::types::kMaxNumVoicesUnison>& sync_pos,
    const std::array<int32_t, instruments::classic::types::kNumSources>& wave_index_increments) {
	const instruments::classic::audio::backend::BlockValues& cfg = *block.values;
	const instruments::classic::audio::controls::DualSourceControls& c = block.dual();
	const bool stereo_unison = c.stereo_unison;

	for (int32_t u = 0; u < block.config->voicing.unison.count; u++) {

		const deluge::dsp::fixed::PanAmplitudes unison_pan_amplitudes = deluge::dsp::fixed::pan_amplitudes(
		    stereo_unison ? block.config->voicing.unison.pans[u] : deluge::dsp::Q<31>{});
		const dsp::Q<30> unison_amplitude_l = unison_pan_amplitudes.left;
		const dsp::Q<30> unison_amplitude_r = unison_pan_amplitudes.right;

		// The two sources' phase increments. One too high abandons every remaining unison part: the parts ascend in
		// frequency, so the rest are too high as well.
		std::array<dsp::UQ<32>, instruments::classic::types::kNumSources> phase_increments{};
		for (int32_t s = 0; s < instruments::classic::types::kNumSources; s++) {
			phase_increments[s] = block.parts[u].slots[s].phase_increment_stored_value;
		}

		// If overall pitch adjusted...
		if (c.overall_pitch_adjust != dsp::Q<24>::one()) {
			for (int32_t s = 0; s < instruments::classic::types::kNumSources; s++) {
				if (!instruments::classic::audio::controls::adjust_pitch(phase_increments[s], c.overall_pitch_adjust)) {
					return;
				}
			}
		}

		// If individual source pitch adjusted...
		for (int32_t s = 0; s < instruments::classic::types::kNumSources; s++) {
			if (!instruments::classic::audio::controls::adjust_pitch(phase_increments[s], c.pitch_adjust[s])) {
				return;
			}
		}

		std::array<RingSource, instruments::classic::types::kNumSources> ring_mod_sources{};
		for (int32_t s = 0; s < instruments::classic::types::kNumSources; s++) {
			// The pulse width only matters to a square wave, but is cheap to work out for any
			const auto pulse_width =
			    static_cast<int32_t>(instruments::classic::audio::controls::pulse_width_from(c.phase_width[s]));

			ring_mod_sources[s] = RingSource{
			    .part = &block.parts[u].slots[s],
			    .phase_increment = phase_increments[s],
			    .pulse_width = pulse_width,
			    .wave_table = block.voice_block->wave_tables[s],
			    .wave_index_last = static_cast<int32_t>(block.levels->wave_indexes_last_time[s]),
			    .wave_index_increment = wave_index_increments[s],
			    .osc_type = block.config->sources[s].osc_type,
			    .retrigger_phase = block.config->engine.osc_retrigger_phase[s],
			};
		}

		render_unison_part(ring_mod_sources[0], ring_mod_sources[1], cfg.doing_osc_sync, sync_pos[u], cfg.has_filters,
		                   cfg.cpu_direness, c.filter_gain, unison_amplitude_l, unison_amplitude_r, stereo_unison,
		                   block.osc_buffer, block.num_samples, block.spare_buffers[2], block.spare_buffers[3],
		                   block.sync_scratch);
	}
}

namespace {
/// @brief The two sources' product, Q30, times the level, rounded: the high words as the ring mod has them. The
/// level's format folds in the scale, so the product's word is the output sample.
[[gnu::always_inline]] inline dsp::Q<31> ring_product(dsp::Q<31> a, dsp::Q<31> b, dsp::Q<31> amplitude) {
	return dsp::reinterpret_bits<dsp::Q<31>>(mul_r(mul(a, b), amplitude));
}
} // namespace

dsp::Q<31> RingModEngine::level(bool has_filters, dsp::Q<28> filter_gain, instruments::classic::types::OscType source0,
                                instruments::classic::types::OscType source1) {
	using dsp::Q;
	// 2^27, times the gain rounded to Q27 and back at Q31. Each step saturates: two wavetables or supersaws reach full
	// scale unfiltered, and the resonant ladders' compensation passes it.
	Q<31> amplitude = dsp::q<31>(0.0625);
	if (has_filters) {
		amplitude = as_sat<Q<31>>(mul_r(amplitude, filter_gain));
	}
	// Sine and triangle waves come out bigger in fixed-amplitude rendering, so the others are compensated
	for (const instruments::classic::types::OscType type : {source0, source1}) {
		if (type == instruments::classic::types::OscType::Saw
		    || type == instruments::classic::types::OscType::AnalogSaw2) {
			amplitude = scale_shl_sat<1>(amplitude);
		}
		else if (type == instruments::classic::types::OscType::Wavetable
		         || type == instruments::classic::types::OscType::Supersaw) {
			amplitude = scale_shl_sat<2>(amplitude);
		}
	}
	return amplitude;
}

void RingModEngine::render_unison_part(const RingSource& src0, const RingSource& src1, bool do_osc_sync,
                                       dsp::UQ<32> osc_sync_pos, bool has_filters, int32_t cpu_direness,
                                       dsp::Q<28> filter_gain, dsp::Q<30> unison_amplitude_l,
                                       dsp::Q<30> unison_amplitude_r, bool stereo_unison, dsp::Q<31>* osc_buffer,
                                       int32_t num_samples, dsp::Q<31>* scratch0, dsp::Q<31>* scratch1,
                                       std::span<dsp::Q<31>> sync_scratch) {

	using dsp::Q;
	const Q<31> amplitude_for_ring_mod = level(has_filters, filter_gain, src0.osc_type, src1.osc_type);

	const std::array<const RingSource*, instruments::classic::types::kNumSources> sources{&src0, &src1};
	const std::array<dsp::Q<31>*, instruments::classic::types::kNumSources> scratch{scratch0, scratch1};

	for (int32_t s = 0; s < 2; s++) {
		// Source 0 can never be the synced (slave) oscillator — it is the master.
		bool synced = (s == 0) ? false : do_osc_sync;
		const RingSource& source = *sources[s];

		// Both ring-moddable wave families render through their persistent per-source engine (VA or wavetable) via
		// its render_into. Ring-mod renders the raw wave: no amplitude applied, amplitude 0. The hard-sync master is
		// source 0 (phase osc_sync_pos, increment src0.phase_increment).
		// The master's phase and increment are the resetter's
		// NOLINTBEGIN(readability-suspicious-call-argument)
		const instruments::classic::audio::backend::BlockControls controls =
		    instruments::classic::audio::controls::make_block_controls(
		        dsp::Q<31>{}, dsp::Q<31>{}, source.pulse_width, /*apply_amplitude=*/false, synced, osc_sync_pos,
		        src0.phase_increment, source.retrigger_phase, cpu_direness);
		// NOLINTEND(readability-suspicious-call-argument)
		const std::span<dsp::Q<31>> out{scratch[s], static_cast<size_t>(num_samples)};
		const std::span<dsp::Q<31>> sync_block = sync_scratch.first(static_cast<size_t>(num_samples));
		std::visit(
		    [&]<class Held>(Held& held) {
			    if constexpr (std::is_same_v<Held, VirtualAnalogSource>) {
				    held.render_into(controls, source.phase_increment, out, sync_block);
			    }
			    else if constexpr (std::is_same_v<Held, SupersawSource>) {
				    held.render_into(controls, source.phase_increment, source.wave_index_last,
					                 source.wave_index_increment, out, sync_block);
			    }
			    else if constexpr (std::is_same_v<Held, WavetableSource>) {
				    held.render_into(controls, source.wave_table, source.wave_index_last, source.wave_index_increment,
					                 source.phase_increment, out, sync_block);
			    }
			    else {
				    // No oscillator held (a mode change under a live voice): a silent wave
				    std::ranges::fill(out, dsp::Q<31>{});
			    }
		    },
		    source.part->oscillator());
	}

	dsp::Q<31>* __restrict__ output = osc_buffer;
	dsp::Q<31>* __restrict__ input0 = scratch0;
	dsp::Q<31>* __restrict__ input1 = scratch1;

	if (stereo_unison) {
		dsp::Q<31> const* const osc_buffer_end = osc_buffer + 2 * num_samples;
		do {
			const dsp::Q<31> out = ring_product(*input0, *input1, amplitude_for_ring_mod);
			instruments::classic::audio::backend::add_panned(output, out, unison_amplitude_l, unison_amplitude_r);
			output += 2;
			input0++;
			input1++;
		} while (output != osc_buffer_end);
	}
	else {
		dsp::Q<31> const* const osc_buffer_end = osc_buffer + num_samples;
		do {
			instruments::classic::audio::backend::add_into(output,
			                                               ring_product(*input0, *input1, amplitude_for_ring_mod));
			input0++;
			input1++;
		} while (++output != osc_buffer_end);
	}
}

} // namespace deluge::synth
