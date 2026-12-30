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

#include "model/project_bridge/param_ids.h"

#include "modulation/params/param.h"
#include "project/owner_plugin.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "ui/controls/follow.h"

#include "definitions_cxx.hpp"
#include "modulation/patch/patch_cable.h"

#include "host/chains/params.h"
#include "host/params/rows.h"
#include "instruments/classic/cables.h"
#include "project/doc_drum.h"
#include "project/doc_output.h"
#include "project/song.h"

import std.compat;
import deluge.instruments.classic.params;
import deluge.note_devices.arp.params;

namespace deluge::bridge {

namespace params = deluge::modulation::params;
namespace instrument = deluge::instruments::classic;
namespace host_chain = deluge::host::chains;

// The runtime's numbering may move only with the engines' maps; these anchor each run's ends and sizes.
static_assert(instrument::params::runtime_index(instrument::params::kVolumePostFX) == params::FIRST_GLOBAL);
static_assert(deluge::host::params::kExpressionPitchBend.value == X_PITCH_BEND);
static_assert(deluge::host::params::kExpressionSlide.value == Y_SLIDE_TIMBRE);
static_assert(deluge::host::params::kExpressionPressure.value == Z_PRESSURE);
// Each legacy enumerator is the runtime index of its param's id; a new enumerator adds its assert.
// patched params
static_assert(instrument::params::runtime_index(instrument::params::kOscAVolume) == params::LOCAL_OSC_A_VOLUME);
static_assert(instrument::params::runtime_index(instrument::params::kOscBVolume) == params::LOCAL_OSC_B_VOLUME);
static_assert(instrument::params::runtime_index(instrument::params::kVolume) == params::LOCAL_VOLUME);
static_assert(instrument::params::runtime_index(instrument::params::kNoiseVolume) == params::LOCAL_NOISE_VOLUME);
static_assert(instrument::params::runtime_index(instrument::params::kModulator1Volume)
              == params::LOCAL_MODULATOR_0_VOLUME);
static_assert(instrument::params::runtime_index(instrument::params::kModulator2Volume)
              == params::LOCAL_MODULATOR_1_VOLUME);
static_assert(instrument::params::runtime_index(instrument::params::kWaveFold) == params::LOCAL_FOLD);
static_assert(instrument::params::runtime_index(instrument::params::kModulator1Feedback)
              == params::LOCAL_MODULATOR_0_FEEDBACK);
static_assert(instrument::params::runtime_index(instrument::params::kModulator2Feedback)
              == params::LOCAL_MODULATOR_1_FEEDBACK);
static_assert(instrument::params::runtime_index(instrument::params::kCarrier1Feedback)
              == params::LOCAL_CARRIER_0_FEEDBACK);
static_assert(instrument::params::runtime_index(instrument::params::kCarrier2Feedback)
              == params::LOCAL_CARRIER_1_FEEDBACK);
static_assert(instrument::params::runtime_index(instrument::params::kLpfResonance) == params::LOCAL_LPF_RESONANCE);
static_assert(instrument::params::runtime_index(instrument::params::kHpfResonance) == params::LOCAL_HPF_RESONANCE);
static_assert(instrument::params::runtime_index(instrument::params::kEnv1Sustain) == params::LOCAL_ENV_0_SUSTAIN);
static_assert(instrument::params::runtime_index(instrument::params::kEnv2Sustain) == params::LOCAL_ENV_1_SUSTAIN);
static_assert(instrument::params::runtime_index(instrument::params::kEnv3Sustain) == params::LOCAL_ENV_2_SUSTAIN);
static_assert(instrument::params::runtime_index(instrument::params::kEnv4Sustain) == params::LOCAL_ENV_3_SUSTAIN);
static_assert(instrument::params::runtime_index(instrument::params::kLpfMorph) == params::LOCAL_LPF_MORPH);
static_assert(instrument::params::runtime_index(instrument::params::kHpfMorph) == params::LOCAL_HPF_MORPH);
static_assert(instrument::params::runtime_index(instrument::params::kOscAPhaseWidth)
              == params::LOCAL_OSC_A_PHASE_WIDTH);
static_assert(instrument::params::runtime_index(instrument::params::kOscBPhaseWidth)
              == params::LOCAL_OSC_B_PHASE_WIDTH);
static_assert(instrument::params::runtime_index(instrument::params::kOscAWavetablePosition)
              == params::LOCAL_OSC_A_WAVE_INDEX);
static_assert(instrument::params::runtime_index(instrument::params::kOscBWavetablePosition)
              == params::LOCAL_OSC_B_WAVE_INDEX);
static_assert(instrument::params::runtime_index(instrument::params::kPan) == params::LOCAL_PAN);
static_assert(instrument::params::runtime_index(instrument::params::kLpfFrequency) == params::LOCAL_LPF_FREQ);
static_assert(instrument::params::runtime_index(instrument::params::kPitch) == params::LOCAL_PITCH_ADJUST);
static_assert(instrument::params::runtime_index(instrument::params::kOscAPitch) == params::LOCAL_OSC_A_PITCH_ADJUST);
static_assert(instrument::params::runtime_index(instrument::params::kOscBPitch) == params::LOCAL_OSC_B_PITCH_ADJUST);
static_assert(instrument::params::runtime_index(instrument::params::kModulator1Pitch)
              == params::LOCAL_MODULATOR_0_PITCH_ADJUST);
static_assert(instrument::params::runtime_index(instrument::params::kModulator2Pitch)
              == params::LOCAL_MODULATOR_1_PITCH_ADJUST);
static_assert(instrument::params::runtime_index(instrument::params::kHpfFrequency) == params::LOCAL_HPF_FREQ);
static_assert(instrument::params::runtime_index(instrument::params::kLfo2Rate) == params::LOCAL_LFO_LOCAL_FREQ_1);
static_assert(instrument::params::runtime_index(instrument::params::kLfo4Rate) == params::LOCAL_LFO_LOCAL_FREQ_2);
static_assert(instrument::params::runtime_index(instrument::params::kEnv1Attack) == params::LOCAL_ENV_0_ATTACK);
static_assert(instrument::params::runtime_index(instrument::params::kEnv2Attack) == params::LOCAL_ENV_1_ATTACK);
static_assert(instrument::params::runtime_index(instrument::params::kEnv3Attack) == params::LOCAL_ENV_2_ATTACK);
static_assert(instrument::params::runtime_index(instrument::params::kEnv4Attack) == params::LOCAL_ENV_3_ATTACK);
static_assert(instrument::params::runtime_index(instrument::params::kEnv1Decay) == params::LOCAL_ENV_0_DECAY);
static_assert(instrument::params::runtime_index(instrument::params::kEnv2Decay) == params::LOCAL_ENV_1_DECAY);
static_assert(instrument::params::runtime_index(instrument::params::kEnv3Decay) == params::LOCAL_ENV_2_DECAY);
static_assert(instrument::params::runtime_index(instrument::params::kEnv4Decay) == params::LOCAL_ENV_3_DECAY);
static_assert(instrument::params::runtime_index(instrument::params::kEnv1Release) == params::LOCAL_ENV_0_RELEASE);
static_assert(instrument::params::runtime_index(instrument::params::kEnv2Release) == params::LOCAL_ENV_1_RELEASE);
static_assert(instrument::params::runtime_index(instrument::params::kEnv3Release) == params::LOCAL_ENV_2_RELEASE);
static_assert(instrument::params::runtime_index(instrument::params::kEnv4Release) == params::LOCAL_ENV_3_RELEASE);
static_assert(instrument::params::runtime_index(instrument::params::kDx7Level) == params::LOCAL_DX7_LEVEL);
static_assert(instrument::params::runtime_index(instrument::params::kDx7AmpMod) == params::LOCAL_DX7_AMP_MOD);
static_assert(instrument::params::runtime_index(instrument::params::kDx7Pitch) == params::LOCAL_DX7_PITCH_ADJUST);
static_assert(instrument::params::runtime_index(instrument::params::kVolumePostFX) == params::GLOBAL_VOLUME_POST_FX);
static_assert(instrument::params::runtime_index(instrument::params::kVolumePostReverbSend)
              == params::GLOBAL_VOLUME_POST_REVERB_SEND);
static_assert(instrument::params::runtime_index(instrument::params::kReverbAmount) == params::GLOBAL_REVERB_AMOUNT);
static_assert(instrument::params::runtime_index(instrument::params::kModFXDepth) == params::GLOBAL_MOD_FX_DEPTH);
static_assert(instrument::params::runtime_index(instrument::params::kDelayFeedback) == params::GLOBAL_DELAY_FEEDBACK);
static_assert(instrument::params::runtime_index(instrument::params::kDelayRate) == params::GLOBAL_DELAY_RATE);
static_assert(instrument::params::runtime_index(instrument::params::kModFXRate) == params::GLOBAL_MOD_FX_RATE);
static_assert(instrument::params::runtime_index(instrument::params::kLfo1Rate) == params::GLOBAL_LFO_FREQ_1);
static_assert(instrument::params::runtime_index(instrument::params::kLfo3Rate) == params::GLOBAL_LFO_FREQ_2);
static_assert(instrument::params::runtime_index(instrument::params::kArpRate) == params::GLOBAL_ARP_RATE);
// a sound's unpatched params
static_assert(instrument::params::kStutterRate.value == params::UNPATCHED_START + params::UNPATCHED_STUTTER_RATE);
static_assert(instrument::params::kBass.value == params::UNPATCHED_START + params::UNPATCHED_BASS);
static_assert(instrument::params::kTreble.value == params::UNPATCHED_START + params::UNPATCHED_TREBLE);
static_assert(instrument::params::kBassFreq.value == params::UNPATCHED_START + params::UNPATCHED_BASS_FREQ);
static_assert(instrument::params::kTrebleFreq.value == params::UNPATCHED_START + params::UNPATCHED_TREBLE_FREQ);
static_assert(instrument::params::kSampleRateReduction.value
              == params::UNPATCHED_START + params::UNPATCHED_SAMPLE_RATE_REDUCTION);
static_assert(instrument::params::kBitcrushAmount.value == params::UNPATCHED_START + params::UNPATCHED_BITCRUSHING);
static_assert(instrument::params::kModFXOffset.value == params::UNPATCHED_START + params::UNPATCHED_MOD_FX_OFFSET);
static_assert(instrument::params::kModFXFeedback.value == params::UNPATCHED_START + params::UNPATCHED_MOD_FX_FEEDBACK);
static_assert(instrument::params::kCompressorShape.value
              == params::UNPATCHED_START + params::UNPATCHED_SIDECHAIN_SHAPE);
static_assert(instrument::params::kCompressorThreshold.value
              == params::UNPATCHED_START + params::UNPATCHED_COMPRESSOR_THRESHOLD);
static_assert(instrument::params::kPortamento.value == params::UNPATCHED_START + params::UNPATCHED_PORTAMENTO);
// a global effectable's unpatched params
static_assert(host_chain::param::kStutterRate.value == params::UNPATCHED_START + params::UNPATCHED_STUTTER_RATE);
static_assert(host_chain::param::kBass.value == params::UNPATCHED_START + params::UNPATCHED_BASS);
static_assert(host_chain::param::kTreble.value == params::UNPATCHED_START + params::UNPATCHED_TREBLE);
static_assert(host_chain::param::kBassFreq.value == params::UNPATCHED_START + params::UNPATCHED_BASS_FREQ);
static_assert(host_chain::param::kTrebleFreq.value == params::UNPATCHED_START + params::UNPATCHED_TREBLE_FREQ);
static_assert(host_chain::param::kSampleRateReduction.value
              == params::UNPATCHED_START + params::UNPATCHED_SAMPLE_RATE_REDUCTION);
static_assert(host_chain::param::kBitcrushAmount.value == params::UNPATCHED_START + params::UNPATCHED_BITCRUSHING);
static_assert(host_chain::param::kModFXOffset.value == params::UNPATCHED_START + params::UNPATCHED_MOD_FX_OFFSET);
static_assert(host_chain::param::kModFXFeedback.value == params::UNPATCHED_START + params::UNPATCHED_MOD_FX_FEEDBACK);
static_assert(host_chain::param::kCompressorShape.value == params::UNPATCHED_START + params::UNPATCHED_SIDECHAIN_SHAPE);
static_assert(host_chain::param::kCompressorThreshold.value
              == params::UNPATCHED_START + params::UNPATCHED_COMPRESSOR_THRESHOLD);
static_assert(host_chain::param::kModFXRate.value == params::UNPATCHED_START + params::UNPATCHED_MOD_FX_RATE);
static_assert(host_chain::param::kModFXDepth.value == params::UNPATCHED_START + params::UNPATCHED_MOD_FX_DEPTH);
static_assert(host_chain::param::kDelayRate.value == params::UNPATCHED_START + params::UNPATCHED_DELAY_RATE);
static_assert(host_chain::param::kDelayFeedback.value == params::UNPATCHED_START + params::UNPATCHED_DELAY_AMOUNT);
static_assert(host_chain::param::kPan.value == params::UNPATCHED_START + params::UNPATCHED_PAN);
static_assert(host_chain::param::kLpfFrequency.value == params::UNPATCHED_START + params::UNPATCHED_LPF_FREQ);
static_assert(host_chain::param::kLpfResonance.value == params::UNPATCHED_START + params::UNPATCHED_LPF_RES);
static_assert(host_chain::param::kLpfMorph.value == params::UNPATCHED_START + params::UNPATCHED_LPF_MORPH);
static_assert(host_chain::param::kHpfFrequency.value == params::UNPATCHED_START + params::UNPATCHED_HPF_FREQ);
static_assert(host_chain::param::kHpfResonance.value == params::UNPATCHED_START + params::UNPATCHED_HPF_RES);
static_assert(host_chain::param::kHpfMorph.value == params::UNPATCHED_START + params::UNPATCHED_HPF_MORPH);
static_assert(host_chain::param::kReverbAmount.value == params::UNPATCHED_START + params::UNPATCHED_REVERB_SEND_AMOUNT);
static_assert(host_chain::param::kVolume.value == params::UNPATCHED_START + params::UNPATCHED_VOLUME);
static_assert(host_chain::param::kSidechainCompressorVolume.value
              == params::UNPATCHED_START + params::UNPATCHED_SIDECHAIN_VOLUME);
static_assert(host_chain::param::kPitchAdjust.value == params::UNPATCHED_START + params::UNPATCHED_PITCH_ADJUST);
static_assert(host_chain::param::kTempo.value == params::UNPATCHED_START + params::UNPATCHED_TEMPO);
static_assert(instrument::params::kParamBlocks[0].count == params::kNumParams);
static_assert(instrument::params::kUnpatchedFirstId == params::UNPATCHED_START);
static_assert(instrument::params::kParamBlocks[1].count == params::UNPATCHED_SOUND_MAX_NUM);
static_assert(host_chain::kFirstId == params::UNPATCHED_START);
static_assert(host_chain::kParamBlock.count == params::UNPATCHED_GLOBAL_MAX_NUM);
static_assert(instrument::params::kParamBlocks.size() <= deluge::project::kEngineParamBlocks);
// An unpatched set not yet named (kind NONE) is numbered and stored the same whichever kind it becomes.
static_assert(instrument::params::kUnpatchedFirstId == host_chain::kFirstId);

static_assert(static_cast<int>(instrument::Polarity::Unipolar) == static_cast<int>(::Polarity::Unipolar));
static_assert(static_cast<int>(instrument::Polarity::Bipolar) == static_cast<int>(::Polarity::Bipolar));

deluge::plugin::ParamId cableDepthIdOf(uint32_t word) {
	return instrument::cable_depth_of_word(word);
}

uint32_t cableWordOf(deluge::plugin::ParamId depth) {
	return instrument::cable_word_of(depth);
}

deluge::plugin::ParamId depthOfCableWord(deluge::plugin::ParamId cable) {
	return cableDepthIdOf(cable.value);
}

deluge::plugin::ParamId cableWordIdOf(deluge::plugin::ParamId depth) {
	return deluge::plugin::ParamId{cableWordOf(depth)};
}

bool ownerNamesParam(const deluge::project::Song& song, const deluge::project::OwnerId& owner,
                     deluge::plugin::ParamId id) {
	bool sound = false;
	if (owner.kind == deluge::project::OwnerId::Kind::INSTRUMENT) {
		const deluge::project::DocOutput* output = song.output_structure.find(owner.id);
		sound = output != nullptr && static_cast<bool>(output->instrument);
	}
	else if (owner.kind == deluge::project::OwnerId::Kind::DRUM) {
		const deluge::project::DocDrum* drum = song.drum_structure.find(owner.id);
		sound = drum != nullptr && drum->identity->drum_type == DrumType::SOUND;
	}
	return !sound || instrument::params::runtime_slot(id).has_value();
}

deluge::plugin::ParamId paramIdOf(params::Kind kind, int32_t index) {
	const auto at = static_cast<uint32_t>(index);
	if (kind == params::Kind::PatchCable) { // the index is the runtime's packed cable word
		return cableDepthIdOf(at);
	}
	// An unpatched set reports NONE until its owner's init names it; runtime_param_id numbers it as unpatched.
	return deluge::host::params::runtime_param_id(kind, at).value_or(deluge::plugin::ParamId{at});
}

std::optional<int32_t> runtimeIndexOf(params::Kind kind, deluge::plugin::ParamId id) {
	switch (kind) {
	case params::Kind::Patched:
	case params::Kind::UnpatchedSound: {
		std::optional<instrument::params::RuntimeSlot> slot = instrument::params::runtime_slot(id);
		const auto set = kind == params::Kind::Patched ? instrument::params::RuntimeSet::Patched
		                                               : instrument::params::RuntimeSet::Unpatched;
		if (!slot || slot->set != set) {
			return std::nullopt;
		}
		return slot->index;
	}
	case params::Kind::None:
		// An unpatched set its owner's init has not named yet may be either kind's; both number from the same first id.
		if (std::optional<int32_t> index = runtimeIndexOf(params::Kind::UnpatchedSound, id)) {
			return index;
		}
		return runtimeIndexOf(params::Kind::UnpatchedGlobal, id);
	case params::Kind::UnpatchedGlobal:
		if (std::optional<uint8_t> index = host_chain::find_runtime_index(id)) {
			return *index;
		}
		return std::nullopt;
	case params::Kind::PatchCable:
		return static_cast<int32_t>(cableWordOf(id));
	default:
		return static_cast<int32_t>(id.value);
	}
}

std::optional<RuntimeParam> runtimeParamOf(project::OwnerPlugin owner, deluge::project::ParamTarget target) {
	switch (target.space) {
	case deluge::project::ParamSpace::MIDI_CC:
		return RuntimeParam{params::Kind::Midi, static_cast<int32_t>(target.id.value)};
	case deluge::project::ParamSpace::EXPRESSION:
		return RuntimeParam{params::Kind::Expression, static_cast<int32_t>(target.id.value)};
	case deluge::project::ParamSpace::ARP:
		if (target.id.value >= deluge::note_devices::arp::params::kParamCount) {
			return std::nullopt;
		}
		return RuntimeParam{params::Kind::Arp, static_cast<int32_t>(target.id.value)};
	case deluge::project::ParamSpace::ENGINE:
		break;
	}
	if (owner == project::OwnerPlugin::GLOBAL_EFFECTABLE) {
		std::optional<uint8_t> index = host_chain::find_runtime_index(target.id);
		if (!index) {
			return std::nullopt;
		}
		return RuntimeParam{params::Kind::UnpatchedGlobal, *index};
	}
	if (instrument::is_cable_depth(target.id)) {
		return RuntimeParam{params::Kind::PatchCable, static_cast<int32_t>(cableWordOf(target.id))};
	}
	std::optional<instrument::params::RuntimeSlot> slot = instrument::params::runtime_slot(target.id);
	if (!slot) {
		return std::nullopt;
	}
	return RuntimeParam{slot->set == instrument::params::RuntimeSet::Patched ? params::Kind::Patched
	                                                                         : params::Kind::UnpatchedSound,
	                    slot->index};
}

std::optional<deluge::project::ParamTarget> targetOf(project::OwnerPlugin owner, params::Kind kind, int32_t index) {
	if (kind == params::Kind::None) { // an unpatched set its owner's init has not named yet
		kind = owner == project::OwnerPlugin::INSTRUMENT ? params::Kind::UnpatchedSound : params::Kind::UnpatchedGlobal;
	}
	const deluge::plugin::ParamId id = paramIdOf(kind, index);
	deluge::project::PluginParam turned{.target = deluge::project::engine_target(id.value)};
	switch (kind) {
	case params::Kind::Midi:
		turned.target.space = deluge::project::ParamSpace::MIDI_CC;
		break;
	case params::Kind::Expression:
		turned.target.space = deluge::project::ParamSpace::EXPRESSION;
		break;
	case params::Kind::Arp:
		turned.target.space = deluge::project::ParamSpace::ARP;
		break;
	case params::Kind::PatchCable:
		// A cable is the instrument's, and its depth is in no table: what the word names is the target as it stands.
		return owner == project::OwnerPlugin::INSTRUMENT ? std::optional{turned.target} : std::nullopt;
	case params::Kind::Patched:
	case params::Kind::UnpatchedSound:
		turned.plugin = project::OwnerPlugin::INSTRUMENT;
		break;
	case params::Kind::UnpatchedGlobal:
		turned.plugin = project::OwnerPlugin::GLOBAL_EFFECTABLE;
		break;
	case params::Kind::None:
	case params::Kind::Static:
	default: // a kind with no follow, or a value that is no kind
		return std::nullopt;
	}
	return deluge::ui::controls::follow_target(owner, turned, deluge::host::params::has_engine_param);
}

std::optional<size_t> laneIndexOf(const deluge::project::DocParamSet& store, params::Kind kind, int32_t index) {
	if (index < 0) {
		return std::nullopt;
	}
	return store.indexOf(paramIdOf(kind, index));
}

deluge::plugin::ParamId firstParamId(params::Kind kind) {
	return paramIdOf(kind, 0);
}

deluge::project::ParamSpace spaceOf(params::Kind kind) {
	switch (kind) {
	case params::Kind::Expression:
		return deluge::project::ParamSpace::EXPRESSION;
	case params::Kind::Midi:
		return deluge::project::ParamSpace::MIDI_CC;
	case params::Kind::Arp:
		return deluge::project::ParamSpace::ARP;
	default:
		return deluge::project::ParamSpace::ENGINE;
	}
}

std::optional<deluge::project::DocParamSet>* storeFor(deluge::project::DocParamManager& doc, params::Kind kind) {
	switch (kind) {
	case params::Kind::Patched:
		return &doc.engine_params[0];
	case params::Kind::None: // an unpatched set its owner's init has not named yet
	case params::Kind::UnpatchedSound:
	case params::Kind::UnpatchedGlobal:
		return &doc.engine_params[1];
	case params::Kind::Expression:
		return &doc.expression;
	case params::Kind::Arp:
		return &doc.arp;
	default:
		return nullptr;
	}
}

const std::optional<deluge::project::DocParamSet>* storeFor(const deluge::project::DocParamManager& doc,
                                                            params::Kind kind) {
	return storeFor(const_cast<deluge::project::DocParamManager&>(doc), kind);
}

deluge::project::ParamAddress addressOf(deluge::project::OwnerId owner, params::Kind kind, int32_t index,
                                        std::optional<uint32_t> clip_id) {
	return {owner, spaceOf(kind), paramIdOf(kind, index), clip_id};
}

} // namespace deluge::bridge
