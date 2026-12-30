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

#include "instruments/classic/cable_acceptance.h"

#include "effects/words.h"
#include "instruments/classic/cables.h"
#include "instruments/classic/engine_params.h"
#include "instruments/classic/sound_state.h"
#include "instruments/classic/state_access.h"
#include "instruments/classic/words.h"
#include "plugin/types/param.h"
#include "plugin/types/sync.h"
import std;
import deluge.instruments.classic.params;

namespace deluge::instruments::classic {

namespace {

/// Whether @p source is a voice's own (an envelope, a local LFO, the note's expression, velocity, note, random).
constexpr bool is_local(PatchSource source) {
	return source >= PatchSource::Envelope0 && source != PatchSource::None;
}

/// Whether @p id is a param of each voice (its row's scope): the only params a voice's own source reaches.
constexpr bool is_per_voice(plugin::ParamId id) {
	const plugin::ParamInfo* row = plugin::find_param(params::kParams, id);
	return row != nullptr && row->scope == plugin::ParamScope::PerVoice;
}

/// Whether @p source is one of the four envelopes.
constexpr bool is_envelope(PatchSource source) {
	return source >= PatchSource::Envelope0 && source <= PatchSource::Envelope3;
}

/// What a cable's acceptance reads of a sound: its engine, its filters' modes and LFO1's and LFO3's sync.
struct CableFacts {
	SynthMode mode;
	effects::LpfMode lpf_mode;
	effects::HpfMode hpf_mode;
	plugin::SyncLevel lfo1_sync;
	plugin::SyncLevel lfo3_sync;
};

bool allowed_by(PatchSource source, plugin::ParamId destination, const CableFacts& state, bool is_drum) {
	if (source == PatchSource::Note && is_drum) {
		return false;
	}
	if (destination == kAnyDestination) {
		return true;
	}
	if (is_local(source) && !is_per_voice(destination)) {
		return false;
	}
	// Only the playing engine's params, and the sound's own, take a cable
	if (!param_is_live(state.mode, destination)) {
		return false;
	}
	const bool fm = state.mode == SynthMode::Fm;
	// The DX7's own params take the sources their oscillator A counterparts take in DX7 mode
	if (const std::optional<plugin::ParamId> osc_a = osc_a_counterpart(destination)) {
		destination = *osc_a;
	}
	const auto is = [&](plugin::ParamId id) { return destination == id; };
	if (is(params::kVolume)) {
		return !is_envelope(source) && source != PatchSource::Sidechain;
	}
	if (is(params::kOscAPhaseWidth)) {
		return !fm;
	}
	if (is(params::kOscBPhaseWidth) || is(params::kNoiseVolume)) {
		return !fm;
	}
	if (is(params::kOscAVolume)) {
		return state.mode != SynthMode::Ringmod;
	}
	if (is(params::kOscBVolume)) {
		return state.mode != SynthMode::Ringmod;
	}
	if (is(params::kCarrier1Feedback) || is(params::kCarrier2Feedback) || is(params::kModulator1Volume)
	    || is(params::kModulator2Volume) || is(params::kModulator1Pitch) || is(params::kModulator2Pitch)
	    || is(params::kModulator1Feedback) || is(params::kModulator2Feedback)) {
		return fm;
	}
	if (is(params::kLpfFrequency) || is(params::kLpfMorph) || is(params::kLpfResonance)) {
		return state.lpf_mode != effects::LpfMode::Off;
	}
	if (is(params::kHpfFrequency) || is(params::kHpfMorph) || is(params::kHpfResonance)) {
		return state.hpf_mode != effects::HpfMode::Off;
	}
	if (is(params::kLfo1Rate)) {
		return state.lfo1_sync == plugin::SyncLevel::None;
	}
	if (is(params::kLfo3Rate)) {
		return state.lfo3_sync == plugin::SyncLevel::None;
	}
	if (is(params::kVolumePostFX)) {
		return false;
	}
	if (is(params::kPitch)) {
		return source != PatchSource::X;
	}
	if (is(params::kVolumePostReverbSend)) {
		return source == PatchSource::Sidechain;
	}
	return true;
}

} // namespace

bool cable_allowed(PatchSource source, plugin::ParamId destination, const SoundState& state, bool is_drum) {
	return allowed_by(source, destination,
	                  {.mode = synth_mode(state),
	                   .lpf_mode = sound_effects(state).filter.lpf_mode,
	                   .hpf_mode = sound_effects(state).filter.hpf_mode,
	                   .lfo1_sync = lfo(state, 0).sync_level,
	                   .lfo3_sync = lfo(state, 2).sync_level},
	                  is_drum);
}

} // namespace deluge::instruments::classic
