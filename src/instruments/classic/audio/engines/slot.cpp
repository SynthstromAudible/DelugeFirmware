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
import deluge.dsp.fixed.tables;
import deluge.instruments.classic.audio.backend;
import deluge.instruments.classic.audio.controls;
import deluge.instruments.classic.audio.sources;
import deluge.instruments.classic.audio.voicing;
import deluge.instruments.classic.types;

namespace deluge::instruments::classic::audio::engines {

namespace {

/// The top semitone's ratio as a UQ8.24 rate: an own-rate increment's limit at octave 3's shift, before the cents and
/// the unison detune. For a 44.1 kHz sample it leaves two semitones under 2^31, more than osc cents, master cents and
/// the unison detune (up to 125 cents) add; a sample at another rate keeps less.
constexpr dsp::UQ<24> kOwnRateLimit =
    dsp::uq<24>(static_cast<double>(dsp::fixed::tables::semitone_ratio(11).raw()) / static_cast<double>(1 << 24));

/// The slot's increment word for a wave's UQ0.32 increment.
constexpr dsp::UQ<32> slot_word(dsp::UQ<32> increment) {
	return increment;
}

/// The slot's increment word for a sample's or input's UQ8.24 read rate.
constexpr dsp::UQ<32> slot_word(dsp::UQ<24> increment) {
	// Crossing: the slot holds one increment word for every source, a wave's UQ0.32 or a sample's or input's UQ8.24
	// read rate, and each source reads it in its own format.
	return dsp::reinterpret_bits<dsp::UQ<32>>(increment);
}

/// Source @p s's increment in each part below the count, stored in its slot; a part with none goes inactive.
template <int F>
void store(const backend::EngineNote& note, int32_t s, const UnisonIncrements<F>& increments) {
	for (int32_t u = 0; u < note.config->voicing.unison.count; u++) {
		sources::SourceSlot& slot = note.parts[u].slots[s];
		if (increments[u].has_value()) {
			slot.phase_increment_stored_value = slot_word(*increments[u]);
		}
		else {
			slot.active = false; // too high to render (above 22.05 kHz)
		}
	}
}

/// Source @p s goes inactive in each part below the count.
void silence(const backend::EngineNote& note, int32_t s) {
	for (int32_t u = 0; u < note.config->voicing.unison.count; u++) {
		note.parts[u].slots[s].active = false;
	}
}

} // namespace

std::optional<dsp::UQ<24>> own_rate_increment(dsp::UQ<24> neutral, int32_t transposed_note_code) {
	using dsp::Q;
	const controls::OctaveSplit split = controls::split_octave(transposed_note_code);
	// The neutral rate's word read as Q0.31 (a rate under 128) times the semitone's Q1.30 ratio: Q2.29 of the rate over
	// 128, whose word read as UQ8.24 is the rate over 4, at octave 5 (notes 60 to 71). The octave's shift places it.
	const Q<29> product =
	    mul(dsp::fixed::tables::semitone_ratio(split.semitone), dsp::reinterpret_bits<Q<31>>(neutral));
	// Crossing: the product's word read as the rate it places.
	const dsp::UQ<24> quarter = dsp::reinterpret_bits<dsp::UQ<24>>(product);
	const int32_t shift_left = split.octave - 3;
	if (shift_left <= 0) {
		return scale_shr_floor(quarter, -shift_left);
	}
	if (shift_left >= 32 || quarter >= scale_shr_floor(kOwnRateLimit, shift_left)) {
		return std::nullopt;
	}
	return scale_shl_wrap(quarter, shift_left);
}

bool mark_active(const backend::EngineNote& note, Silence silence) {
	const synth::NoteSetup& setup = *note.setup;
	for (int32_t s = 0; s < instruments::classic::types::kNumSources; s++) {
		const bool can_sound = setup.sources[s].ever_active && setup.sources[s].playable;
		if (!can_sound && silence == Silence::Refused) {
			return false;
		}
		for (int32_t u = 0; u < note.config->voicing.unison.count; u++) {
			note.parts[u].slots[s].active = can_sound;
		}
	}
	return true;
}

bool start_sources(const backend::EngineNote& note) {
	const synth::NoteSetup& setup = *note.setup;
	const voicing::SoundConfig& config = *note.config;
	for (int32_t s = 0; s < instruments::classic::types::kNumSources; s++) {
		if (!setup.sources[s].ever_active) [[unlikely]] {
			continue;
		}
		for (int32_t u = 0; u < config.voicing.unison.count; u++) {
			// Only a part marked active: among other things, a SAMPLE source then has a sample loaded
			sources::SourceSlot& slot = note.parts[u].slots[s];
			if (slot.active
			    && !slot.note_on(setup.sources[s], note.samples_late, config.engine.osc_retrigger_phase[s], note.reset,
			                     config.engine.mode, note.note_code, note.velocity, note.priority_rating, *note.noise))
			    [[unlikely]] {
				return false;
			}
		}
	}
	return true;
}

void retire_slot_parts(std::span<voicing::UnisonPart> parts, int32_t from, bool deleting_song) {
	for (voicing::UnisonPart& part : parts.subspan(from)) {
		for (sources::SourceSlot& slot : part.slots) {
			slot.unassign(deleting_song);
		}
	}
}

bool SlotEngine::note_on(const backend::EngineNote& note) {
	(void)mark_active(note, Silence::Allowed); // a source that cannot sound stays inactive
	calculate_phase_increments(note);
	return start_sources(note);
}

void SlotEngine::calculate_phase_increments(const backend::EngineNote& note) {
	const synth::NoteSetup& setup = *note.setup;
	const voicing::SoundConfig& config = *note.config;
	for (int32_t s = 0; s < instruments::classic::types::kNumSources; s++) {
		const synth::SourceSetup& source = setup.sources[s];
		if (!source.ever_active) {
			silence(note, s);
			continue;
		}
		const int32_t code = note.note_code + config.voicing.transpose + source.transpose;
		if (sources::plays_at_own_rate(source.osc_type, config.engine.mode)) {
			// Crossing: the source's neutral increment is the stored UQ8.24 word of the setup.
			const auto neutral = dsp::UQ<24>::from_raw(static_cast<uint32_t>(source.neutral_phase_increment));
			const std::optional<dsp::UQ<24>> base = own_rate_increment(neutral, code);
			if (!base.has_value()) {
				silence(note, s);
				continue;
			}
			store(note, s, unison_increments(*base, source.fine_tuner, config.voicing));
		}
		else {
			const std::optional<dsp::UQ<32>> base = controls::wave_phase_increment(code);
			if (!base.has_value()) {
				silence(note, s);
				continue;
			}
			store(note, s, unison_increments(*base, source.fine_tuner, config.voicing));
		}
	}
}

} // namespace deluge::instruments::classic::audio::engines
