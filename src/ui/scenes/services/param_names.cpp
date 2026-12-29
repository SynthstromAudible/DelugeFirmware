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

#include "ui/scenes/services/param_names.h"

#include "effects/words.h"
#include "host/chains/params.h"
#include "host/params/rows.h"
#include "plugin/types/param.h"
#include "plugin/types/param_kind.h"
#include "project/owner_plugin.h"

import deluge.ui.l10n.id;
import std.compat;
import deluge.instruments.classic.state;
import deluge.instruments.classic.params;
import deluge.note_devices.arp.params;

namespace deluge::ui::scenes::services {

using l10n::TextId;

namespace {

/// @brief The name of a patched param, nullopt for an id that names no param.
std::optional<TextId> patched_name(plugin::ParamId id) {
	switch (id.value) {
	case instruments::classic::params::kOscAVolume.value:
		return TextId::ParamLocalOscAVolume;
	case instruments::classic::params::kOscBVolume.value:
		return TextId::ParamLocalOscBVolume;
	case instruments::classic::params::kVolume.value:
		return TextId::ParamLocalVolume;
	case instruments::classic::params::kNoiseVolume.value:
		return TextId::ParamLocalNoiseVolume;
	case instruments::classic::params::kModulator1Volume.value:
		return TextId::ParamLocalModulator0Volume;
	case instruments::classic::params::kModulator2Volume.value:
		return TextId::ParamLocalModulator1Volume;
	case instruments::classic::params::kWaveFold.value:
		return TextId::Wavefolder;
	case instruments::classic::params::kModulator1Feedback.value:
		return TextId::ParamLocalModulator0Feedback;
	case instruments::classic::params::kModulator2Feedback.value:
		return TextId::ParamLocalModulator1Feedback;
	case instruments::classic::params::kCarrier1Feedback.value:
		return TextId::ParamLocalCarrier0Feedback;
	case instruments::classic::params::kCarrier2Feedback.value:
		return TextId::ParamLocalCarrier1Feedback;
	case instruments::classic::params::kLpfResonance.value:
		return TextId::ParamLocalLpfResonance;
	case instruments::classic::params::kHpfResonance.value:
		return TextId::ParamLocalHpfResonance;
	case instruments::classic::params::kEnv1Sustain.value:
		return TextId::ParamLocalEnv0Sustain;
	case instruments::classic::params::kEnv2Sustain.value:
		return TextId::ParamLocalEnv1Sustain;
	case instruments::classic::params::kEnv3Sustain.value:
		return TextId::ParamLocalEnv2Sustain;
	case instruments::classic::params::kEnv4Sustain.value:
		return TextId::ParamLocalEnv3Sustain;
	case instruments::classic::params::kLpfMorph.value:
		return TextId::ParamLocalLpfMorph;
	case instruments::classic::params::kHpfMorph.value:
		return TextId::ParamLocalHpfMorph;
	case instruments::classic::params::kOscAPhaseWidth.value:
		return TextId::ParamLocalOscAPhaseWidth;
	case instruments::classic::params::kOscBPhaseWidth.value:
		return TextId::ParamLocalOscBPhaseWidth;
	case instruments::classic::params::kOscAWavetablePosition.value:
		return TextId::ParamLocalOscAWaveIndex;
	case instruments::classic::params::kOscBWavetablePosition.value:
		return TextId::ParamLocalOscBWaveIndex;
	case instruments::classic::params::kPan.value:
		return TextId::ParamLocalPan;
	case instruments::classic::params::kLpfFrequency.value:
		return TextId::ParamLocalLpfFreq;
	case instruments::classic::params::kPitch.value:
		return TextId::ParamLocalPitchAdjust;
	case instruments::classic::params::kOscAPitch.value:
		return TextId::ParamLocalOscAPitchAdjust;
	case instruments::classic::params::kDx7Level.value:
		return TextId::ParamLocalDx7Level;
	case instruments::classic::params::kDx7AmpMod.value:
		return TextId::ParamLocalDx7AmpMod;
	case instruments::classic::params::kDx7Pitch.value:
		return TextId::ParamLocalDx7PitchAdjust;
	case instruments::classic::params::kOscBPitch.value:
		return TextId::ParamLocalOscBPitchAdjust;
	case instruments::classic::params::kModulator1Pitch.value:
		return TextId::ParamLocalModulator0PitchAdjust;
	case instruments::classic::params::kModulator2Pitch.value:
		return TextId::ParamLocalModulator1PitchAdjust;
	case instruments::classic::params::kHpfFrequency.value:
		return TextId::ParamLocalHpfFreq;
	case instruments::classic::params::kLfo2Rate.value:
		return TextId::ParamLocalLfoLocalFreq1;
	case instruments::classic::params::kLfo4Rate.value:
		return TextId::ParamLocalLfoLocalFreq2;
	case instruments::classic::params::kEnv1Attack.value:
		return TextId::ParamLocalEnv0Attack;
	case instruments::classic::params::kEnv2Attack.value:
		return TextId::ParamLocalEnv1Attack;
	case instruments::classic::params::kEnv3Attack.value:
		return TextId::ParamLocalEnv2Attack;
	case instruments::classic::params::kEnv4Attack.value:
		return TextId::ParamLocalEnv3Attack;
	case instruments::classic::params::kEnv1Decay.value:
		return TextId::ParamLocalEnv0Decay;
	case instruments::classic::params::kEnv2Decay.value:
		return TextId::ParamLocalEnv1Decay;
	case instruments::classic::params::kEnv3Decay.value:
		return TextId::ParamLocalEnv2Decay;
	case instruments::classic::params::kEnv4Decay.value:
		return TextId::ParamLocalEnv3Decay;
	case instruments::classic::params::kEnv1Release.value:
		return TextId::ParamLocalEnv0Release;
	case instruments::classic::params::kEnv2Release.value:
		return TextId::ParamLocalEnv1Release;
	case instruments::classic::params::kEnv3Release.value:
		return TextId::ParamLocalEnv2Release;
	case instruments::classic::params::kEnv4Release.value:
		return TextId::ParamLocalEnv3Release;
	case instruments::classic::params::kVolumePostFX.value:
		return TextId::ParamGlobalVolumePostFx;
	case instruments::classic::params::kVolumePostReverbSend.value:
		return TextId::ParamGlobalVolumePostReverbSend;
	case instruments::classic::params::kReverbAmount.value:
		return TextId::ParamGlobalReverbAmount;
	case instruments::classic::params::kModFXDepth.value:
		return TextId::ParamGlobalModFxDepth;
	case instruments::classic::params::kDelayFeedback.value:
		return TextId::ParamGlobalDelayFeedback;
	case instruments::classic::params::kDelayRate.value:
		return TextId::ParamGlobalDelayRate;
	case instruments::classic::params::kModFXRate.value:
		return TextId::ParamGlobalModFxRate;
	case instruments::classic::params::kLfo1Rate.value:
		return TextId::ParamGlobalLfoFreq1;
	case instruments::classic::params::kLfo3Rate.value:
		return TextId::ParamGlobalLfoFreq2;
	case instruments::classic::params::kArpRate.value:
		return TextId::ParamGlobalArpRate;
	}
	return std::nullopt;
}

/// @brief The name of a sound's unpatched param, nullopt for an id that names no param.
std::optional<TextId> unpatched_sound_name(plugin::ParamId id) {
	switch (id.value) {
	case instruments::classic::params::kStutterRate.value:
		return TextId::StutterRate;
	case instruments::classic::params::kBass.value:
		return TextId::Bass;
	case instruments::classic::params::kTreble.value:
		return TextId::Treble;
	case instruments::classic::params::kBassFreq.value:
		return TextId::BassFrequency;
	case instruments::classic::params::kTrebleFreq.value:
		return TextId::TrebleFrequency;
	case instruments::classic::params::kSampleRateReduction.value:
		return TextId::Decimation;
	case instruments::classic::params::kBitcrushAmount.value:
		return TextId::Bitcrush;
	case instruments::classic::params::kModFXOffset.value:
		return TextId::ModfxOffset;
	case instruments::classic::params::kModFXFeedback.value:
		return TextId::ModfxFeedback;
	case instruments::classic::params::kCompressorShape.value:
		return TextId::SidechainShape;
	case instruments::classic::params::kCompressorThreshold.value:
		return TextId::Threshold;
	case instruments::classic::params::kPortamento.value:
		return TextId::Portamento;
	}
	return std::nullopt;
}

/// @brief The name of a global effectable's unpatched param, nullopt for an id that names no param.
std::optional<TextId> unpatched_global_name(plugin::ParamId id) {
	switch (id.value) {
	case host::chains::param::kStutterRate.value:
		return TextId::StutterRate;
	case host::chains::param::kBass.value:
		return TextId::Bass;
	case host::chains::param::kTreble.value:
		return TextId::Treble;
	case host::chains::param::kBassFreq.value:
		return TextId::BassFrequency;
	case host::chains::param::kTrebleFreq.value:
		return TextId::TrebleFrequency;
	case host::chains::param::kSampleRateReduction.value:
		return TextId::Decimation;
	case host::chains::param::kBitcrushAmount.value:
		return TextId::Bitcrush;
	case host::chains::param::kModFXOffset.value:
		return TextId::ModfxOffset;
	case host::chains::param::kModFXFeedback.value:
		return TextId::ModfxFeedback;
	case host::chains::param::kCompressorShape.value:
		return TextId::SidechainShape;
	case host::chains::param::kCompressorThreshold.value:
		return TextId::Threshold;
	case host::chains::param::kModFXRate.value:
		return TextId::ModFxRate;
	case host::chains::param::kModFXDepth.value:
		return TextId::ModFxDepth;
	case host::chains::param::kDelayRate.value:
		return TextId::DelayRate;
	case host::chains::param::kDelayFeedback.value:
		return TextId::DelayAmount;
	case host::chains::param::kPan.value:
		return TextId::Pan;
	case host::chains::param::kLpfFrequency.value:
		return TextId::LpfFrequency;
	case host::chains::param::kLpfResonance.value:
		return TextId::LpfResonance;
	case host::chains::param::kLpfMorph.value:
		return TextId::LpfMorph;
	case host::chains::param::kHpfFrequency.value:
		return TextId::HpfFrequency;
	case host::chains::param::kHpfResonance.value:
		return TextId::HpfResonance;
	case host::chains::param::kHpfMorph.value:
		return TextId::HpfMorph;
	case host::chains::param::kReverbAmount.value:
		return TextId::ReverbAmount;
	case host::chains::param::kVolume.value:
		return TextId::MasterLevel;
	case host::chains::param::kSidechainCompressorVolume.value:
		return TextId::SidechainLevel;
	case host::chains::param::kPitchAdjust.value:
		return TextId::MasterPitch;
	case host::chains::param::kTempo.value:
		return TextId::Tempo;
	}
	return std::nullopt;
}

/// @brief The name of an expression axis, nullopt for an id that names no param.
std::optional<TextId> expression_name(plugin::ParamId id) {
	switch (id.value) {
	case deluge::host::params::kExpressionPitchBend.value:
		return TextId::PitchBend;
	case deluge::host::params::kExpressionSlide.value:
		return TextId::ModWheel;
	case deluge::host::params::kExpressionPressure.value:
		return TextId::ChannelPressure;
	}
	return std::nullopt;
}

/// @brief A patched param's short name's id; nullopt for an id that names no param.
std::optional<TextId> patched_short(plugin::ParamId id) {
	switch (id.value) {
	case instruments::classic::params::kOscAVolume.value:
		return TextId::ParamShortOscAVolume;
	case instruments::classic::params::kOscBVolume.value:
		return TextId::ParamShortOscBVolume;
	case instruments::classic::params::kVolume.value:
		return TextId::ParamShortVolume;
	case instruments::classic::params::kNoiseVolume.value:
		return TextId::ParamShortNoiseVolume;
	case instruments::classic::params::kModulator1Volume.value:
		return TextId::ParamShortModulator1Volume;
	case instruments::classic::params::kModulator2Volume.value:
		return TextId::ParamShortModulator2Volume;
	case instruments::classic::params::kWaveFold.value:
		return TextId::ParamShortWaveFold;
	case instruments::classic::params::kModulator1Feedback.value:
		return TextId::ParamShortModulator1Feedback;
	case instruments::classic::params::kModulator2Feedback.value:
		return TextId::ParamShortModulator2Feedback;
	case instruments::classic::params::kCarrier1Feedback.value:
		return TextId::ParamShortCarrier1Feedback;
	case instruments::classic::params::kCarrier2Feedback.value:
		return TextId::ParamShortCarrier2Feedback;
	case instruments::classic::params::kLpfResonance.value:
		return TextId::ParamShortLpfResonance;
	case instruments::classic::params::kHpfResonance.value:
		return TextId::ParamShortHpfResonance;
	case instruments::classic::params::kEnv1Sustain.value:
		return TextId::ParamShortEnv1Sustain;
	case instruments::classic::params::kEnv2Sustain.value:
		return TextId::ParamShortEnv2Sustain;
	case instruments::classic::params::kEnv3Sustain.value:
		return TextId::ParamShortEnv3Sustain;
	case instruments::classic::params::kEnv4Sustain.value:
		return TextId::ParamShortEnv4Sustain;
	case instruments::classic::params::kLpfMorph.value:
		return TextId::ParamShortLpfMorph;
	case instruments::classic::params::kHpfMorph.value:
		return TextId::ParamShortHpfMorph;
	case instruments::classic::params::kOscAPhaseWidth.value:
		return TextId::ParamShortOscAPhaseWidth;
	case instruments::classic::params::kOscBPhaseWidth.value:
		return TextId::ParamShortOscBPhaseWidth;
	case instruments::classic::params::kOscAWavetablePosition.value:
		return TextId::ParamShortOscAWavetablePosition;
	case instruments::classic::params::kOscBWavetablePosition.value:
		return TextId::ParamShortOscBWavetablePosition;
	case instruments::classic::params::kPan.value:
		return TextId::ParamShortPan;
	case instruments::classic::params::kLpfFrequency.value:
		return TextId::ParamShortLpfFrequency;
	case instruments::classic::params::kPitch.value:
		return TextId::ParamShortPitch;
	case instruments::classic::params::kOscAPitch.value:
		return TextId::ParamShortOscAPitch;
	case instruments::classic::params::kDx7Level.value:
		return TextId::ParamShortDx7Level;
	case instruments::classic::params::kDx7AmpMod.value:
		return TextId::ParamShortDx7AmpMod;
	case instruments::classic::params::kDx7Pitch.value:
		return TextId::ParamShortDx7Pitch;
	case instruments::classic::params::kOscBPitch.value:
		return TextId::ParamShortOscBPitch;
	case instruments::classic::params::kModulator1Pitch.value:
		return TextId::ParamShortModulator1Pitch;
	case instruments::classic::params::kModulator2Pitch.value:
		return TextId::ParamShortModulator2Pitch;
	case instruments::classic::params::kHpfFrequency.value:
		return TextId::ParamShortHpfFrequency;
	case instruments::classic::params::kLfo2Rate.value:
		return TextId::ParamShortLfo2Rate;
	case instruments::classic::params::kLfo4Rate.value:
		return TextId::ParamShortLfo4Rate;
	case instruments::classic::params::kEnv1Attack.value:
		return TextId::ParamShortEnv1Attack;
	case instruments::classic::params::kEnv2Attack.value:
		return TextId::ParamShortEnv2Attack;
	case instruments::classic::params::kEnv3Attack.value:
		return TextId::ParamShortEnv3Attack;
	case instruments::classic::params::kEnv4Attack.value:
		return TextId::ParamShortEnv4Attack;
	case instruments::classic::params::kEnv1Decay.value:
		return TextId::ParamShortEnv1Decay;
	case instruments::classic::params::kEnv2Decay.value:
		return TextId::ParamShortEnv2Decay;
	case instruments::classic::params::kEnv3Decay.value:
		return TextId::ParamShortEnv3Decay;
	case instruments::classic::params::kEnv4Decay.value:
		return TextId::ParamShortEnv4Decay;
	case instruments::classic::params::kEnv1Release.value:
		return TextId::ParamShortEnv1Release;
	case instruments::classic::params::kEnv2Release.value:
		return TextId::ParamShortEnv2Release;
	case instruments::classic::params::kEnv3Release.value:
		return TextId::ParamShortEnv3Release;
	case instruments::classic::params::kEnv4Release.value:
		return TextId::ParamShortEnv4Release;
	case instruments::classic::params::kVolumePostFX.value:
		return TextId::ParamShortVolumePostFx;
	case instruments::classic::params::kVolumePostReverbSend.value:
		return TextId::ParamShortVolumePostReverbSend;
	case instruments::classic::params::kReverbAmount.value:
		return TextId::ParamShortReverbAmount;
	case instruments::classic::params::kModFXDepth.value:
		return TextId::ParamShortModFxDepth;
	case instruments::classic::params::kDelayFeedback.value:
		return TextId::ParamShortDelayFeedback;
	case instruments::classic::params::kDelayRate.value:
		return TextId::ParamShortDelayRate;
	case instruments::classic::params::kModFXRate.value:
		return TextId::ParamShortModFxRate;
	case instruments::classic::params::kLfo1Rate.value:
		return TextId::ParamShortLfo1Rate;
	case instruments::classic::params::kLfo3Rate.value:
		return TextId::ParamShortLfo3Rate;
	case instruments::classic::params::kArpRate.value:
		return TextId::ParamShortArpRate;
	}
	return std::nullopt;
}

/// @brief Whether the param is a low-pass morph.
bool is_lpf_morph(plugin::ParamKind kind, plugin::ParamId id) {
	return (kind == plugin::ParamKind::Patched && id == instruments::classic::params::kLpfMorph)
	       || (kind == plugin::ParamKind::UnpatchedGlobal && id == host::chains::param::kLpfMorph);
}

/// @brief Whether the param is a high-pass morph.
bool is_hpf_morph(plugin::ParamKind kind, plugin::ParamId id) {
	return (kind == plugin::ParamKind::Patched && id == instruments::classic::params::kHpfMorph)
	       || (kind == plugin::ParamKind::UnpatchedGlobal && id == host::chains::param::kHpfMorph);
}

/// @brief An arp param's name (deluge.note_devices.arp.params), whoever holds the arp.
std::optional<TextId> arp_name(plugin::ParamId id) {
	switch (id.value) {
	case note_devices::arp::params::kRate.value:
		return TextId::ArpRateMenuTitle;
	case note_devices::arp::params::kGate.value:
		return TextId::ArpGateMenuTitle;
	case note_devices::arp::params::kRhythm.value:
		return TextId::ArpRhythmMenuTitle;
	case note_devices::arp::params::kSequenceLength.value:
		return TextId::ArpSequenceLengthMenuTitle;
	case note_devices::arp::params::kChordPolyphony.value:
		return TextId::ArpChordPolyphonyMenuTitle;
	case note_devices::arp::params::kRatchetAmount.value:
		return TextId::ArpRatchetsMenuTitle;
	case note_devices::arp::params::kNoteProbability.value:
		return TextId::NoteProbabilityMenuTitle;
	case note_devices::arp::params::kReverseProbability.value:
		return TextId::ReverseProbabilityMenuTitle;
	case note_devices::arp::params::kBassProbability.value:
		return TextId::ArpBassProbabilityMenuTitle;
	case note_devices::arp::params::kSwapProbability.value:
		return TextId::ArpSwapProbabilityMenuTitle;
	case note_devices::arp::params::kGlideProbability.value:
		return TextId::ArpGlideProbabilityMenuTitle;
	case note_devices::arp::params::kChordProbability.value:
		return TextId::ArpChordProbabilityMenuTitle;
	case note_devices::arp::params::kRatchetProbability.value:
		return TextId::ArpRatchetProbabilityMenuTitle;
	case note_devices::arp::params::kSpreadGate.value:
		return TextId::ArpSpreadGateMenuTitle;
	case note_devices::arp::params::kSpreadOctave.value:
		return TextId::ArpSpreadOctaveMenuTitle;
	case note_devices::arp::params::kSpreadVelocity.value:
		return TextId::SpreadVelocityMenuTitle;
	}
	return std::nullopt;
}

/// @brief The name of the param @p id in @p plugin's table, or nullopt where the table names none.
std::optional<TextId> plugin_param_name(project::OwnerPlugin plugin, plugin::ParamId id) {
	if (plugin == project::OwnerPlugin::GLOBAL_EFFECTABLE) {
		return unpatched_global_name(id);
	}
	return instruments::classic::params::is_patched(id) ? patched_name(id) : unpatched_sound_name(id);
}

} // namespace

TextId expression_param_name(plugin::ParamId id) {
	return expression_name(id).value_or(TextId::None);
}

TextId arp_param_name(plugin::ParamId id) {
	return arp_name(id).value_or(TextId::None);
}

TextId param_name(project::OwnerPlugin plugin, plugin::ParamId id) {
	return plugin_param_name(plugin, id).value_or(TextId::None);
}

TextId param_name(project::OwnerPlugin plugin, plugin::ParamId id, effects::LpfMode lpf, effects::HpfMode hpf) {
	// The ladder filters repurpose morph, so they name it after what it does. The SVF modes really do morph, and a
	// filter that is off has no morph param at all, so both keep the default name.
	const bool chain = plugin == project::OwnerPlugin::GLOBAL_EFFECTABLE;
	if (id == (chain ? host::chains::param::kLpfMorph : instruments::classic::params::kLpfMorph)
	    && effects::filter_family(lpf) == effects::FilterFamily::LpLadder) {
		return TextId::LpfDrive;
	}
	if (id == (chain ? host::chains::param::kHpfMorph : instruments::classic::params::kHpfMorph)
	    && effects::filter_family(hpf) == effects::FilterFamily::HpLadder) {
		return TextId::HpfFm;
	}
	return param_name(plugin, id);
}

TextId param_name(plugin::ParamKind kind, plugin::ParamId id) {
	std::optional<TextId> name;
	switch (kind) {
	case plugin::ParamKind::Patched:
		name = patched_name(id);
		break;
	case plugin::ParamKind::UnpatchedSound:
		name = unpatched_sound_name(id);
		break;
	case plugin::ParamKind::UnpatchedGlobal:
		name = unpatched_global_name(id);
		break;
	case plugin::ParamKind::Expression:
		name = expression_name(id);
		break;
	case plugin::ParamKind::Arp:
		name = arp_name(id);
		break;
	default: // no names: no kind, a static param, a MIDI CC, a cable
		break;
	}
	return name.value_or(TextId::None);
}

TextId param_name(plugin::ParamKind kind, plugin::ParamId id, effects::LpfMode lpf, effects::HpfMode hpf) {
	// The ladder filters repurpose morph, so they name it after what it does. The SVF modes really do morph, and a
	// filter that is off has no morph param at all, so both keep the default name.
	if (is_lpf_morph(kind, id) && effects::filter_family(lpf) == effects::FilterFamily::LpLadder) {
		return TextId::LpfDrive;
	}
	if (is_hpf_morph(kind, id) && effects::filter_family(hpf) == effects::FilterFamily::HpLadder) {
		return TextId::HpfFm;
	}
	return param_name(kind, id);
}

TextId param_name_at(plugin::ParamKind kind, uint32_t index) {
	const std::optional<plugin::ParamId> id = deluge::host::params::runtime_param_id(kind, index);
	return id ? param_name(kind, *id) : TextId::None;
}

TextId param_name_at(plugin::ParamKind kind, uint32_t index, effects::LpfMode lpf, effects::HpfMode hpf) {
	const std::optional<plugin::ParamId> id = deluge::host::params::runtime_param_id(kind, index);
	return id ? param_name(kind, *id, lpf, hpf) : TextId::None;
}

TextId patched_param_short_name(plugin::ParamId id) {
	return patched_short(id).value_or(TextId::Empty);
}

TextId patched_param_short_name(plugin::ParamId id, effects::LpfMode lpf, effects::HpfMode hpf) {
	if (id == instruments::classic::params::kLpfMorph
	    && effects::filter_family(lpf) == effects::FilterFamily::LpLadder) {
		return TextId::ParamShortLpfDrive;
	}
	if (id == instruments::classic::params::kHpfMorph
	    && effects::filter_family(hpf) == effects::FilterFamily::HpLadder) {
		return TextId::ParamShortHpfFm;
	}
	return patched_param_short_name(id);
}

TextId patched_param_short_name_at(uint32_t index) {
	return patched_param_short_name(instruments::classic::params::flat_param_id(index));
}

TextId patched_param_short_name_at(uint32_t index, effects::LpfMode lpf, effects::HpfMode hpf) {
	return patched_param_short_name(instruments::classic::params::flat_param_id(index), lpf, hpf);
}

std::optional<TextId> envelope_param_name(plugin::ParamId id, const EnvelopeModes& modes, bool brief) {
	if (!instruments::classic::params::is_patched(id)) {
		return std::nullopt;
	}
	// The four envelopes' copies of a param are consecutive
	constexpr uint32_t kDecay = instruments::classic::params::kEnv1Decay.value;
	constexpr uint32_t kSustain = instruments::classic::params::kEnv1Sustain.value;
	constexpr uint32_t kRelease = instruments::classic::params::kEnv1Release.value;
	const auto envelope_of = [index = id.value](uint32_t first) -> std::optional<uint32_t> {
		return index >= first && index - first < 4 ? std::optional{index - first} : std::nullopt;
	};
	static constexpr std::array kHold{TextId::ParamLocalEnv0Hold, TextId::ParamLocalEnv1Hold,
	                                  TextId::ParamLocalEnv2Hold, TextId::ParamLocalEnv3Hold};
	static constexpr std::array kLevel{TextId::ParamLocalEnv0Level, TextId::ParamLocalEnv1Level,
	                                   TextId::ParamLocalEnv2Level, TextId::ParamLocalEnv3Level};
	if (const auto e = envelope_of(kDecay); e && modes[*e] == instruments::classic::state::EnvelopeMode::Ahd) {
		return kHold[*e];
	}
	if (const auto e = envelope_of(kRelease); e && modes[*e] == instruments::classic::state::EnvelopeMode::Ahd) {
		const plugin::ParamId decay{kDecay + *e};
		return brief ? patched_param_short_name(decay) : param_name(project::OwnerPlugin::INSTRUMENT, decay);
	}
	if (const auto e = envelope_of(kSustain); e
	                                          && (modes[*e] == instruments::classic::state::EnvelopeMode::Ar
	                                              || modes[*e] == instruments::classic::state::EnvelopeMode::Mpe)) {
		return kLevel[*e];
	}
	return std::nullopt;
}

std::optional<TextId> envelope_param_name_at(plugin::ParamKind kind, uint32_t index, const EnvelopeModes& modes,
                                             bool brief) {
	if (kind != plugin::ParamKind::Patched) {
		return std::nullopt;
	}
	return envelope_param_name(instruments::classic::params::flat_param_id(index), modes, brief);
}

} // namespace deluge::ui::scenes::services
