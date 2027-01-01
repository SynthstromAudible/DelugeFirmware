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

#include "instruments/classic/audio/voice/voice_inputs.h"

module deluge.instruments.classic.audio.engines;

import std.compat;
import deluge.dsp.core;
import deluge.dsp.fixed.vca;
import deluge.instruments.classic.audio.backend;
import deluge.instruments.classic.audio.controls;
import deluge.instruments.classic.audio.ports;
import deluge.instruments.classic.audio.sources;
import deluge.instruments.classic.audio.voicing;
import deluge.instruments.classic.types;
import deluge.synth.engine;
import deluge.synth.source;

namespace deluge::instruments::classic::audio::engines {

namespace {

/// Each part's increment for the note: none in every part when the DX7 cannot sound or is too high to render (above
/// 22.05 kHz).
UnisonIncrements<32> increments_of(const backend::EngineNote& note) {
	const synth::Dx7Setup& dx7 = note.setup->dx7;
	const voicing::SoundConfig& config = *note.config;
	if (!dx7.ever_active) {
		return {};
	}
	const std::optional<dsp::UQ<32>> base =
	    controls::wave_phase_increment(note.note_code + config.voicing.transpose + dx7.transpose);
	if (!base.has_value()) {
		return {};
	}
	return unison_increments(*base, dx7.fine_tuner, config.voicing);
}

} // namespace

Dx7Engine::~Dx7Engine() {
	for (Part& part : parts_) {
		part.dx7.unassign(false);
	}
}

void Dx7Engine::bind(int32_t u, ports::DxVoicePort* port) {
	parts_[u].dx7.bind_port(port);
}

void Dx7Engine::retire_part(int32_t u) {
	if (parts_[u].active) {
		parts_[u].dx7.unassign(false);
	}
	parts_[u].active = false;
}

void Dx7Engine::retire_parts(int32_t from) {
	for (int32_t u = from; u < instruments::classic::types::kMaxNumVoicesUnison; u++) {
		retire_part(u);
	}
}

void Dx7Engine::calculate_phase_increments(const backend::EngineNote& note) {
	const UnisonIncrements<32> increments = increments_of(note);
	const int32_t count = note.config->voicing.unison.count;
	for (int32_t u = 0; u < count; u++) {
		if (const std::optional<dsp::UQ<32>> increment = increments[u]) {
			parts_[u].phase_increment = *increment;
		}
		else {
			retire_part(u);
		}
	}
	retire_parts(count);
}

// The voice's phase draws came first (randomize_osc_phases); here, per part, the DX7's note-on, whose port draws its
// detunes and phases. A voice may be reused while it plays, so a part this note cannot sound, and every part above the
// count, is retired: it gives back the DX7 an earlier note left it.
bool Dx7Engine::note_on(const backend::EngineNote& note) {
	const synth::Dx7Setup& dx7 = note.setup->dx7;
	const UnisonIncrements<32> increments = increments_of(note);
	const int32_t count = note.config->voicing.unison.count;
	for (int32_t u = 0; u < count; u++) {
		if (const std::optional<dsp::UQ<32>> increment = increments[u]) {
			parts_[u].phase_increment = *increment;
			parts_[u].active = true;
		}
		else {
			retire_part(u);
		}
		for (sources::SourceSlot& slot : note.parts[u].slots) {
			slot.active = false; // DX7 mode plays no slot
		}
	}
	retire_parts(count);
	if (!dx7.ever_active) [[unlikely]] {
		return true;
	}
	const backend::SourceNote source_note{
	    .samples_late = note.samples_late,
	    .note_code = note.note_code,
	    .velocity = note.velocity,
	    .priority_rating = note.priority_rating,
	    .dx_patch = dx7.patch,
	    .osc_type = instruments::classic::types::OscType::Dx7,
	};
	for (int32_t u = 0; u < count; u++) {
		if (parts_[u].active && !parts_[u].dx7.note_on(source_note)) [[unlikely]] {
			return false;
		}
	}
	return true;
}

synth::EngineRenderResult Dx7Engine::render(const backend::EngineBlock& block) {
	using dsp::Q;
	const backend::BlockValues& cfg = *block.values;
	const controls::Dx7Controls& c = block.dx7();
	const int32_t num_samples = block.num_samples;
	controls::SourceLevels& levels = *block.levels;

	const Q<31> level = controls::filtered_level(cfg.has_filters, c.volume, c.filter_gain);
	// A new filter gain, or an instant attack on the first block, jumps to the new level rather than ramping to it
	if (levels.take_filter_gain(c.first_render, c.env0_attack, c.filter_gain)) {
		levels.amplitudes_last_time[0] = level;
	}
	const Q<31> start = levels.amplitudes_last_time[0];
	const auto increment = dsp::ramp_step(start, level, num_samples);

	// The buffer starts cleared, both halves for stereo pairs
	const bool stereo = c.in_stereo;
	std::fill_n(block.osc_buffer, (stereo || c.stereo_unison ? 2 : 1) * num_samples, Q<31>{});

	const int32_t count = block.config->voicing.unison.count;
	bool part_ended = false;
	if (cfg.dx7_active_currently) {
		for (int32_t u = 0; u < count; u++) {
			Part& part = parts_[u];
			if (!part.active) {
				continue;
			}
			// The voice's pitch adjust, then the DX7's
			const std::optional<dsp::UQ<32>> adjusted =
			    controls::adjusted_pitch(part.phase_increment, c.overall_pitch_adjust)
			        .and_then(
			            [&](dsp::UQ<32> increment) { return controls::adjusted_pitch(increment, c.pitch_adjust); });
			if (!adjusted.has_value()) {
				continue; // Too high to render
			}
			const dsp::UQ<32> phase_increment = *adjusted;
			const bool stereo_unison = block.config->voicing.unison_spread != 0u && count > 1 && stereo;
			const dsp::fixed::PanAmplitudes pans =
			    dsp::fixed::pan_amplitudes(stereo_unison ? block.config->voicing.unison.pans[u] : Q<31>{});
			const backend::SourceBlock source_block{
			    .osc_buffer = block.osc_buffer,
			    .num_samples = num_samples,
			    .stereo_buffer = stereo,
			    .stereo_unison = stereo_unison,
			    .amplitude_l = pans.left,
			    .amplitude_r = pans.right,
			    .source_amplitude = start,
			    .amplitude_increment = increment,
			    .phase_increment = phase_increment,
			    .sync = std::nullopt,
			    .controls = {},
			    .stereo_scratch = {},
			    .sync_scratch = nullptr,
			    .noise = nullptr,
			    .wavetable = {},
			    .dx7 = {.amp_mod_param = c.amp_mod, .patch_changed = cfg.dx7_patch_changed, .note_code = c.note_code},
			    .sample = {},
			    .input = {},
			};
			if (part.dx7.render(source_block) == synth::SourceRenderResult::Unassign) {
				part_ended = true;
				part.active = false;
				part.dx7.unassign(false);
			}
		}
	}
	levels.amplitudes_last_time[0] = level;

	// A part that ended: perhaps every part has
	bool all_ended = part_ended;
	for (int32_t u = 0; u < count && all_ended; u++) {
		all_ended = !parts_[u].active;
	}
	return {.did_stereo_buffer = stereo, .all_parts_ended = all_ended};
}

void Dx7Engine::release(std::span<voicing::UnisonPart> /*parts*/, const synth::ReleaseInfo& info,
                        int32_t /*priority_rating*/) {
	for (int32_t u = 0; u < info.num_unison; u++) {
		(void)parts_[u].dx7.release({});
	}
}

} // namespace deluge::instruments::classic::audio::engines
