/*
 * Copyright © 2024 Synthstrom Audible Limited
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

#include "modulation/params/param.h"
#include "definitions_cxx.hpp"
#include "gui/l10n/l10n.h"
#include "gui/l10n/strings.h"
#include "model/mod_controllable/filters/filter_config.h"
#include "model/mod_controllable/mod_controllable_audio.h"
#include "model/song/song.h"
#include "processing/sound/sound.h"
#include "util/container/enum_to_string_map.hpp"
#include "util/functions.h"
#include <cstring>
#include <string_view>
#include <utility>

namespace deluge::modulation::params {

bool isParamBipolar(Kind kind, int32_t paramID) {
	return (kind == Kind::PATCH_CABLE) || isParamPan(kind, paramID) || isParamPitch(kind, paramID)
	       || isParamPitchBend(kind, paramID);
}

bool isParamPan(Kind kind, int32_t paramID) {
	return (kind == Kind::PATCHED && paramID == LOCAL_PAN)
	       || (kind == Kind::UNPATCHED_GLOBAL && paramID == UNPATCHED_PAN);
}

bool isParamArpRhythm(Kind kind, int32_t paramID) {
	return (kind == Kind::UNPATCHED_SOUND && paramID == UNPATCHED_ARP_RHYTHM);
}

bool isParamPitch(Kind kind, int32_t paramID) {
	if (kind == Kind::PATCHED) {
		return (paramID == LOCAL_PITCH_ADJUST) || (paramID == LOCAL_OSC_A_PITCH_ADJUST)
		       || (paramID == LOCAL_OSC_B_PITCH_ADJUST) || (paramID == LOCAL_MODULATOR_0_PITCH_ADJUST)
		       || (paramID == LOCAL_MODULATOR_1_PITCH_ADJUST);
	}
	else if (kind == Kind::UNPATCHED_GLOBAL) {
		return static_cast<UnpatchedGlobal>(paramID) == UNPATCHED_PITCH_ADJUST;
	}
	else {
		return false;
	}
}

bool isParamPitchBend(Kind kind, int32_t paramID) {
	return (kind == Kind::EXPRESSION && paramID == Expression::X_PITCH_BEND);
}

bool isParamStutter(Kind kind, int32_t paramID) {
	return (kind == Kind::UNPATCHED_GLOBAL || kind == Kind::UNPATCHED_SOUND)
	       && static_cast<UnpatchedShared>(paramID) == UNPATCHED_STUTTER_RATE;
}

bool isParamQuantizedStutter(Kind kind, int32_t paramID, ModControllableAudio* modControllableAudio) {
	return (kind == Kind::UNPATCHED_GLOBAL || kind == Kind::UNPATCHED_SOUND)
	       && static_cast<UnpatchedShared>(paramID) == UNPATCHED_STUTTER_RATE && modControllableAudio
	       && (modControllableAudio->stutterConfig.useSongStutter
	               ? currentSong->globalEffectable.stutterConfig.quantized
	               : modControllableAudio->stutterConfig.quantized);
}

bool isVibratoPatchCableShortcut(int32_t xDisplay, int32_t yDisplay) {
	if (xDisplay == 6 && yDisplay == 2) {
		return true;
	}
	return false;
}

bool isSidechainPatchCableShortcut(int32_t xDisplay, int32_t yDisplay) {
	if (xDisplay == 10 && yDisplay == 2) {
		return true;
	}
	return false;
}

bool isPatchCableShortcut(int32_t xDisplay, int32_t yDisplay) {
	// vibrato shortcut
	if (isVibratoPatchCableShortcut(xDisplay, yDisplay)) {
		return true;
	}
	// sidechain volume ducking shortcut
	else if (isSidechainPatchCableShortcut(xDisplay, yDisplay)) {
		return true;
	}
	return false;
}

void getPatchCableFromShortcut(int32_t xDisplay, int32_t yDisplay, ParamDescriptor* paramDescriptor) {
	// vibrato shortcut
	if (isVibratoPatchCableShortcut(xDisplay, yDisplay)) {
		paramDescriptor->setToHaveParamAndSource(LOCAL_PITCH_ADJUST, PatchSource::LFO_GLOBAL_1);
	}
	// sidechain volume ducking shortcut
	else if (isSidechainPatchCableShortcut(xDisplay, yDisplay)) {
		paramDescriptor->setToHaveParamAndSource(GLOBAL_VOLUME_POST_REVERB_SEND, PatchSource::SIDECHAIN);
	}
}

char const* getPatchedParamShortName(ParamType type) {
	// clang-format off
	static char const* const NAMES[GLOBAL_NONE] = {
	                                      //          //
	    [LOCAL_OSC_A_VOLUME]             = "Osc1 level",
	    [LOCAL_OSC_B_VOLUME]             = "Osc2 level",
	    [LOCAL_VOLUME]                   = "Level",
	    [LOCAL_NOISE_VOLUME]             = "Noise",
	    [LOCAL_MODULATOR_0_VOLUME]       = "Mod1 level",
	    [LOCAL_MODULATOR_1_VOLUME]       = "Mod2 level",
	    [LOCAL_FOLD]                     = "Wavefold",
	    [LOCAL_MODULATOR_0_FEEDBACK]     = "Mod1 feed",
	    [LOCAL_MODULATOR_1_FEEDBACK]     = "Mod2 feed",
	    [LOCAL_CARRIER_0_FEEDBACK]       = "Osc1 feed",
	    [LOCAL_CARRIER_1_FEEDBACK]       = "Osc2 feed",
	    [LOCAL_LPF_RESONANCE]            = "LPF reso",
	    [LOCAL_HPF_RESONANCE]            = "HPF reso",
	    [LOCAL_ENV_0_SUSTAIN]            = "Env1 sus",
	    [LOCAL_ENV_1_SUSTAIN]            = "Env2 sus",
	    [LOCAL_ENV_2_SUSTAIN]            = "Env3 sus",
	    [LOCAL_ENV_3_SUSTAIN]            = "Env4 sus",
	    [LOCAL_LPF_MORPH]                = "LPF Morph",
	    [LOCAL_HPF_MORPH]                = "HPF Morph",
	    [LOCAL_OSC_A_PHASE_WIDTH]        = "Osc1 PW",
	    [LOCAL_OSC_B_PHASE_WIDTH]        = "Osc2 PW",
	    [LOCAL_OSC_A_WAVE_INDEX]         = "Osc1 wave",
	    [LOCAL_OSC_B_WAVE_INDEX]         = "Osc2 wave",
	    [LOCAL_MODULATOR_0_PHASE_WIDTH]  = "Mod1 PW",
	    [LOCAL_MODULATOR_1_PHASE_WIDTH]  = "Mod2 PW",
	    [LOCAL_PAN]                      = "Pan",
	    [LOCAL_LPF_FREQ]                 = "LPf freq",
	    [LOCAL_PITCH_ADJUST]             = "Pitch",
	    [LOCAL_OSC_A_PITCH_ADJUST]       = "Osc1 pitch",
	    [LOCAL_OSC_B_PITCH_ADJUST]       = "Osc2 pitch",
	    [LOCAL_MODULATOR_0_PITCH_ADJUST] = "Mod1 pitch",
	    [LOCAL_MODULATOR_1_PITCH_ADJUST] = "Mod1 pitch",
	    [LOCAL_HPF_FREQ]                 = "HPF freq",
	    [LOCAL_LFO_LOCAL_FREQ_1]           = "LFO2 rate",
	    [LOCAL_LFO_LOCAL_FREQ_2]           = "LFO4 rate",
	    [LOCAL_ENV_0_ATTACK]             = "Env1attack",
	    [LOCAL_ENV_1_ATTACK]             = "Env2attack",
	    [LOCAL_ENV_2_ATTACK]             = "Env3attack",
	    [LOCAL_ENV_3_ATTACK]             = "Env4attack",
	    [LOCAL_ENV_0_DECAY]              = "Env1 decay",
	    [LOCAL_ENV_1_DECAY]              = "Env2 decay",
	    [LOCAL_ENV_2_DECAY]              = "Env3 decay",
	    [LOCAL_ENV_3_DECAY]              = "Env4 decay",
	    [LOCAL_ENV_0_RELEASE]            = "Env1 rel",
	    [LOCAL_ENV_1_RELEASE]            = "Env2 rel",
	    [LOCAL_ENV_2_RELEASE]            = "Env3 rel",
	    [LOCAL_ENV_3_RELEASE]            = "Env4 rel",
	    [LOCAL_KEOS_SHAPE_A]             = "Keos shape",
	    [LOCAL_KEOS_LEVEL_A]             = "Keos level",
	    [LOCAL_KEOS_SUB_LEVEL]           = "Keos sub lvl",
	    [LOCAL_KEOS_SUB_OCTAVE]          = "Keos sub oct",
	    [LOCAL_KEOS_FILTER_TYPE]         = "Keos filter",
	    [LOCAL_KEOS_AIR_AMOUNT]          = "Keos air amt",
	    [LOCAL_KEOS_AIR_TONE]            = "Keos air tone",
	    [LOCAL_KEOS_FOLD_A]              = "Keos fold",
	    [LOCAL_KEOS_DRIVE_A]             = "Keos drive",
	    [LOCAL_KEOS_CUTOFF]              = "Keos cutoff",
	    [LOCAL_KEOS_RESONANCE]           = "Keos reso",
	    [LOCAL_KEOS_UNISON_MIX]          = "Keos unison",
	    [LOCAL_KEOS_UNISON_DETUNE]       = "Keos unis det",
	    [LOCAL_KEOS_UNISON_HAAS]         = "Keos unis dly",
	    [LOCAL_KEOS_RING_AMT]            = "Keos ring amt",
	    [LOCAL_KEOS_RING_RATE]           = "Keos ring rate",
	    [LOCAL_KEOS_SUB_SHAPE]           = "Keos sub shp",
	    [LOCAL_KEOS_KEY_FOLLOW]          = "Keos key fol",
	    [LOCAL_KEOS_OCTAVE]              = "Keos oct",
	    [LOCAL_KEOS_UNI_DRIFT]           = "Keos uni drf",
	    [LOCAL_KEOS_UNI_OCT]             = "Keos uni oct",
	    [LOCAL_KEOS_UNI_SHAPE]           = "Keos uni shp",
	    [LOCAL_KEOS_ANALOG]              = "Keos analog",
	    [GLOBAL_VOLUME_POST_FX]          = "POSTFXLVL",
	    [GLOBAL_VOLUME_POST_REVERB_SEND] = "Side level",
	    [GLOBAL_REVERB_AMOUNT]           = "Reverb amt",
	    [GLOBAL_MOD_FX_DEPTH]            = "ModFXdepth",
	    [GLOBAL_DELAY_FEEDBACK]          = "Delay feed",
	    [GLOBAL_DELAY_RATE]              = "Delay rate",
	    [GLOBAL_MOD_FX_RATE]             = "ModFX rate",
	    [GLOBAL_LFO_FREQ_1]                = "LFO1 rate",
	    [GLOBAL_LFO_FREQ_2]                = "LFO3 rate",
	    [GLOBAL_ARP_RATE]                = "Arp. rate",
	    [GLOBAL_KEOS_LIMITER]            = "Keos limiter",
	};
	// clang-format on

	if (type < GLOBAL_NONE) {
		return NAMES[type];
	}
	else {
		__builtin_unreachable();
		return nullptr;
	}
}

namespace {
/// AHD, AR and MPE envelopes reuse some of their params for other jobs (see EnvelopeMode): AHD's decay param is its
/// hold and its release param its decay, and AR's and MPE's sustain is their level. Returns the name for the job the
/// param is doing, or nullptr if it's doing its usual one. `modControllable` must own patched params, which means it's
/// a Sound.
char const* envelopeParamNameForMode(ParamType p, ModControllableAudio* modControllable, bool shortName) {
	using enum l10n::String;
	using EnvelopeMode = deluge::modulation::EnvelopeMode;

	auto inGroup = [p](ParamType first) { return p >= first && p < first + kNumEnvelopes; };
	int32_t e;
	if (inGroup(LOCAL_ENV_0_DECAY)) {
		e = p - LOCAL_ENV_0_DECAY;
	}
	else if (inGroup(LOCAL_ENV_0_RELEASE)) {
		e = p - LOCAL_ENV_0_RELEASE;
	}
	else if (inGroup(LOCAL_ENV_0_SUSTAIN)) {
		e = p - LOCAL_ENV_0_SUSTAIN;
	}
	else {
		return nullptr;
	}

	// Formatted names like "Env1 hold" share one buffer: callers copy the name straight away
	static char formatted[24];
	auto format = [e](l10n::String withAsterisk) {
		strncpy(formatted, l10n::get(withAsterisk), sizeof(formatted) - 1);
		formatted[sizeof(formatted) - 1] = 0;
		asterixToInt(formatted, e + 1);
		return formatted;
	};

	switch (static_cast<Sound*>(modControllable)->envelopeConfig[e].mode) {
	case EnvelopeMode::AHD:
		if (inGroup(LOCAL_ENV_0_DECAY)) {
			return format(STRING_FOR_ENV_HOLD_MENU_TITLE);
		}
		if (inGroup(LOCAL_ENV_0_RELEASE)) {
			// Same name the decay param has in ADSR mode
			return shortName ? getPatchedParamShortName(LOCAL_ENV_0_DECAY + e)
			                 : getParamDisplayName(Kind::PATCHED, LOCAL_ENV_0_DECAY + e);
		}
		break;
	case EnvelopeMode::AR:
	case EnvelopeMode::MPE:
		if (inGroup(LOCAL_ENV_0_SUSTAIN)) {
			return format(STRING_FOR_ENV_LEVEL_MENU_TITLE);
		}
		break;
	default:
		break;
	}
	return nullptr;
}
} // namespace

char const* getPatchedParamShortName(ParamType type, ModControllableAudio* modControllable) {
	if (modControllable != nullptr) {
		if (char const* name = envelopeParamNameForMode(type, modControllable, true)) {
			return name;
		}
		// See getParamDisplayName: the ladder filters rename morph after what it actually does.
		if (type == LOCAL_LPF_MORPH
		    && dsp::filter::SpecificFilter(modControllable->lpfMode).getFamily()
		           == dsp::filter::FilterFamily::LP_LADDER) {
			return "LPF Drive";
		}
		if (type == LOCAL_HPF_MORPH
		    && dsp::filter::SpecificFilter(modControllable->hpfMode).getFamily()
		           == dsp::filter::FilterFamily::HP_LADDER) {
			return "HPF FM";
		}
		// The lowpass gate: resonance is its cell's speed, morph how much of the level it sets (VCA)
		if (modControllable->lpfMode == FilterMode::LPG) {
			if (type == LOCAL_LPF_RESONANCE) {
				return "LPG Speed";
			}
			if (type == LOCAL_LPF_MORPH) {
				return "LPG VCA";
			}
		}
	}

	return getPatchedParamShortName(type);
}

char const* getPatchedParamDisplayName(int32_t p) {
	using enum l10n::String;

	static l10n::String const NAMES[GLOBAL_NONE] = {
	    [LOCAL_OSC_A_VOLUME] = STRING_FOR_PARAM_LOCAL_OSC_A_VOLUME,
	    [LOCAL_OSC_B_VOLUME] = STRING_FOR_PARAM_LOCAL_OSC_B_VOLUME,
	    [LOCAL_VOLUME] = STRING_FOR_PARAM_LOCAL_VOLUME,
	    [LOCAL_NOISE_VOLUME] = STRING_FOR_PARAM_LOCAL_NOISE_VOLUME,
	    [LOCAL_MODULATOR_0_VOLUME] = STRING_FOR_PARAM_LOCAL_MODULATOR_0_VOLUME,
	    [LOCAL_MODULATOR_1_VOLUME] = STRING_FOR_PARAM_LOCAL_MODULATOR_1_VOLUME,
	    [LOCAL_FOLD] = STRING_FOR_WAVEFOLDER,
	    [LOCAL_MODULATOR_0_FEEDBACK] = STRING_FOR_PARAM_LOCAL_MODULATOR_0_FEEDBACK,
	    [LOCAL_MODULATOR_1_FEEDBACK] = STRING_FOR_PARAM_LOCAL_MODULATOR_1_FEEDBACK,
	    [LOCAL_CARRIER_0_FEEDBACK] = STRING_FOR_PARAM_LOCAL_CARRIER_0_FEEDBACK,
	    [LOCAL_CARRIER_1_FEEDBACK] = STRING_FOR_PARAM_LOCAL_CARRIER_1_FEEDBACK,
	    [LOCAL_LPF_RESONANCE] = STRING_FOR_PARAM_LOCAL_LPF_RESONANCE,
	    [LOCAL_HPF_RESONANCE] = STRING_FOR_PARAM_LOCAL_HPF_RESONANCE,
	    [LOCAL_ENV_0_SUSTAIN] = STRING_FOR_PARAM_LOCAL_ENV_0_SUSTAIN,
	    [LOCAL_ENV_1_SUSTAIN] = STRING_FOR_PARAM_LOCAL_ENV_1_SUSTAIN,
	    [LOCAL_ENV_2_SUSTAIN] = STRING_FOR_PARAM_LOCAL_ENV_2_SUSTAIN,
	    [LOCAL_ENV_3_SUSTAIN] = STRING_FOR_PARAM_LOCAL_ENV_3_SUSTAIN,
	    [LOCAL_LPF_MORPH] = STRING_FOR_PARAM_LOCAL_LPF_MORPH,
	    [LOCAL_HPF_MORPH] = STRING_FOR_PARAM_LOCAL_HPF_MORPH,
	    [LOCAL_OSC_A_PHASE_WIDTH] = STRING_FOR_PARAM_LOCAL_OSC_A_PHASE_WIDTH,
	    [LOCAL_OSC_B_PHASE_WIDTH] = STRING_FOR_PARAM_LOCAL_OSC_B_PHASE_WIDTH,
	    [LOCAL_OSC_A_WAVE_INDEX] = STRING_FOR_PARAM_LOCAL_OSC_A_WAVE_INDEX,
	    [LOCAL_OSC_B_WAVE_INDEX] = STRING_FOR_PARAM_LOCAL_OSC_B_WAVE_INDEX,
	    [LOCAL_MODULATOR_0_PHASE_WIDTH] = STRING_FOR_PARAM_LOCAL_MODULATOR_0_PHASE_WIDTH,
	    [LOCAL_MODULATOR_1_PHASE_WIDTH] = STRING_FOR_PARAM_LOCAL_MODULATOR_1_PHASE_WIDTH,
	    [LOCAL_PAN] = STRING_FOR_PARAM_LOCAL_PAN,
	    [LOCAL_LPF_FREQ] = STRING_FOR_PARAM_LOCAL_LPF_FREQ,
	    [LOCAL_PITCH_ADJUST] = STRING_FOR_PARAM_LOCAL_PITCH_ADJUST,
	    [LOCAL_OSC_A_PITCH_ADJUST] = STRING_FOR_PARAM_LOCAL_OSC_A_PITCH_ADJUST,
	    [LOCAL_OSC_B_PITCH_ADJUST] = STRING_FOR_PARAM_LOCAL_OSC_B_PITCH_ADJUST,
	    [LOCAL_MODULATOR_0_PITCH_ADJUST] = STRING_FOR_PARAM_LOCAL_MODULATOR_0_PITCH_ADJUST,
	    [LOCAL_MODULATOR_1_PITCH_ADJUST] = STRING_FOR_PARAM_LOCAL_MODULATOR_1_PITCH_ADJUST,
	    [LOCAL_HPF_FREQ] = STRING_FOR_PARAM_LOCAL_HPF_FREQ,
	    [LOCAL_LFO_LOCAL_FREQ_1] = STRING_FOR_PARAM_LOCAL_LFO_LOCAL_FREQ_1,
	    [LOCAL_LFO_LOCAL_FREQ_2] = STRING_FOR_PARAM_LOCAL_LFO_LOCAL_FREQ_2,
	    [LOCAL_ENV_0_ATTACK] = STRING_FOR_PARAM_LOCAL_ENV_0_ATTACK,
	    [LOCAL_ENV_1_ATTACK] = STRING_FOR_PARAM_LOCAL_ENV_1_ATTACK,
	    [LOCAL_ENV_2_ATTACK] = STRING_FOR_PARAM_LOCAL_ENV_2_ATTACK,
	    [LOCAL_ENV_3_ATTACK] = STRING_FOR_PARAM_LOCAL_ENV_3_ATTACK,
	    [LOCAL_ENV_0_DECAY] = STRING_FOR_PARAM_LOCAL_ENV_0_DECAY,
	    [LOCAL_ENV_1_DECAY] = STRING_FOR_PARAM_LOCAL_ENV_1_DECAY,
	    [LOCAL_ENV_2_DECAY] = STRING_FOR_PARAM_LOCAL_ENV_2_DECAY,
	    [LOCAL_ENV_3_DECAY] = STRING_FOR_PARAM_LOCAL_ENV_3_DECAY,
	    [LOCAL_ENV_0_RELEASE] = STRING_FOR_PARAM_LOCAL_ENV_0_RELEASE,
	    [LOCAL_ENV_1_RELEASE] = STRING_FOR_PARAM_LOCAL_ENV_1_RELEASE,
	    [LOCAL_ENV_2_RELEASE] = STRING_FOR_PARAM_LOCAL_ENV_2_RELEASE,
	    [LOCAL_ENV_3_RELEASE] = STRING_FOR_PARAM_LOCAL_ENV_3_RELEASE,
	    [LOCAL_KEOS_SHAPE_A] = STRING_FOR_PARAM_LOCAL_KEOS_SHAPE_A,
	    [LOCAL_KEOS_LEVEL_A] = STRING_FOR_PARAM_LOCAL_KEOS_LEVEL_A,
	    [LOCAL_KEOS_SUB_LEVEL] = STRING_FOR_PARAM_LOCAL_KEOS_SUB_LEVEL,
	    [LOCAL_KEOS_SUB_OCTAVE] = STRING_FOR_PARAM_LOCAL_KEOS_SUB_OCTAVE,
	    [LOCAL_KEOS_FILTER_TYPE] = STRING_FOR_PARAM_LOCAL_KEOS_FILTER_TYPE,
	    [LOCAL_KEOS_AIR_AMOUNT] = STRING_FOR_PARAM_LOCAL_KEOS_AIR_AMOUNT,
	    [LOCAL_KEOS_AIR_TONE] = STRING_FOR_PARAM_LOCAL_KEOS_AIR_TONE,
	    [LOCAL_KEOS_FOLD_A] = STRING_FOR_PARAM_LOCAL_KEOS_FOLD_A,
	    [LOCAL_KEOS_DRIVE_A] = STRING_FOR_PARAM_LOCAL_KEOS_DRIVE_A,
	    [LOCAL_KEOS_CUTOFF] = STRING_FOR_PARAM_LOCAL_KEOS_CUTOFF,
	    [LOCAL_KEOS_RESONANCE] = STRING_FOR_PARAM_LOCAL_KEOS_RESONANCE,
	    [LOCAL_KEOS_UNISON_MIX] = STRING_FOR_PARAM_LOCAL_KEOS_UNISON_MIX,
	    [LOCAL_KEOS_UNISON_DETUNE] = STRING_FOR_PARAM_LOCAL_KEOS_UNISON_DETUNE,
	    [LOCAL_KEOS_UNISON_HAAS] = STRING_FOR_PARAM_LOCAL_KEOS_UNISON_HAAS,
	    [LOCAL_KEOS_RING_AMT] = STRING_FOR_PARAM_LOCAL_KEOS_RING_AMT,
	    [LOCAL_KEOS_RING_RATE] = STRING_FOR_PARAM_LOCAL_KEOS_RING_RATE,
	    [LOCAL_KEOS_SUB_SHAPE] = STRING_FOR_PARAM_LOCAL_KEOS_SUB_SHAPE,
	    [LOCAL_KEOS_KEY_FOLLOW] = STRING_FOR_PARAM_LOCAL_KEOS_KEY_FOLLOW,
	    [LOCAL_KEOS_OCTAVE] = STRING_FOR_PARAM_LOCAL_KEOS_OCTAVE,
	    [LOCAL_KEOS_UNI_DRIFT] = STRING_FOR_PARAM_LOCAL_KEOS_UNI_DRIFT,
	    [LOCAL_KEOS_UNI_OCT] = STRING_FOR_PARAM_LOCAL_KEOS_UNI_OCT,
	    [LOCAL_KEOS_UNI_SHAPE] = STRING_FOR_PARAM_LOCAL_KEOS_UNI_SHAPE,
	    [LOCAL_KEOS_ANALOG] = STRING_FOR_PARAM_LOCAL_KEOS_ANALOG,
	    [GLOBAL_VOLUME_POST_FX] = STRING_FOR_PARAM_GLOBAL_VOLUME_POST_FX,
	    [GLOBAL_VOLUME_POST_REVERB_SEND] = STRING_FOR_PARAM_GLOBAL_VOLUME_POST_REVERB_SEND,
	    [GLOBAL_REVERB_AMOUNT] = STRING_FOR_PARAM_GLOBAL_REVERB_AMOUNT,
	    [GLOBAL_MOD_FX_DEPTH] = STRING_FOR_PARAM_GLOBAL_MOD_FX_DEPTH,
	    [GLOBAL_DELAY_FEEDBACK] = STRING_FOR_PARAM_GLOBAL_DELAY_FEEDBACK,
	    [GLOBAL_DELAY_RATE] = STRING_FOR_PARAM_GLOBAL_DELAY_RATE,
	    [GLOBAL_MOD_FX_RATE] = STRING_FOR_PARAM_GLOBAL_MOD_FX_RATE,
	    [GLOBAL_LFO_FREQ_1] = STRING_FOR_PARAM_GLOBAL_LFO_FREQ_1,
	    [GLOBAL_LFO_FREQ_2] = STRING_FOR_PARAM_GLOBAL_LFO_FREQ_2,
	    [GLOBAL_ARP_RATE] = STRING_FOR_PARAM_GLOBAL_ARP_RATE,
	    [GLOBAL_KEOS_LIMITER] = STRING_FOR_PARAM_GLOBAL_KEOS_LIMITER,
	};

	if (p < GLOBAL_NONE) {
		// These can basically be 13 chars long, or 14 if the last one is a dot.
		return l10n::get(NAMES[p]);
	}
	else {
		return l10n::get(STRING_FOR_NONE);
	}
}

char const* getParamDisplayName(Kind kind, int32_t p) {
	using enum l10n::String;
	if (kind == Kind::PATCHED) {
		return getPatchedParamDisplayName(p);
	}

	if ((kind == Kind::UNPATCHED_SOUND || kind == Kind::UNPATCHED_GLOBAL) && p < (UNPATCHED_NUM_SHARED)) {
		static l10n::String const NAMES[UNPATCHED_NUM_SHARED] = {
		    [UNPATCHED_STUTTER_RATE] = STRING_FOR_STUTTER_RATE,
		    [UNPATCHED_BASS] = STRING_FOR_BASS,
		    [UNPATCHED_TREBLE] = STRING_FOR_TREBLE,
		    [UNPATCHED_BASS_FREQ] = STRING_FOR_BASS_FREQUENCY,
		    [UNPATCHED_TREBLE_FREQ] = STRING_FOR_TREBLE_FREQUENCY,
		    [UNPATCHED_SAMPLE_RATE_REDUCTION] = STRING_FOR_DECIMATION,
		    [UNPATCHED_BITCRUSHING] = STRING_FOR_BITCRUSH,
		    [UNPATCHED_MOD_FX_OFFSET] = STRING_FOR_MODFX_OFFSET,
		    [UNPATCHED_MOD_FX_FEEDBACK] = STRING_FOR_MODFX_FEEDBACK,
		    [UNPATCHED_SIDECHAIN_SHAPE] = STRING_FOR_SIDECHAIN_SHAPE,
		    [UNPATCHED_COMPRESSOR_THRESHOLD] = STRING_FOR_THRESHOLD,
		    [UNPATCHED_SATURATION] = STRING_FOR_SATURATION,
		    [UNPATCHED_ARP_GATE] = STRING_FOR_ARP_GATE_MENU_TITLE,
		    [UNPATCHED_ARP_RHYTHM] = STRING_FOR_ARP_RHYTHM_MENU_TITLE,
		    [UNPATCHED_ARP_SEQUENCE_LENGTH] = STRING_FOR_ARP_SEQUENCE_LENGTH_MENU_TITLE,
		    [UNPATCHED_ARP_CHORD_POLYPHONY] = STRING_FOR_ARP_CHORD_POLYPHONY_MENU_TITLE,
		    [UNPATCHED_ARP_RATCHET_AMOUNT] = STRING_FOR_ARP_RATCHETS_MENU_TITLE,
		    [UNPATCHED_NOTE_PROBABILITY] = STRING_FOR_NOTE_PROBABILITY_MENU_TITLE,
		    [UNPATCHED_REVERSE_PROBABILITY] = STRING_FOR_REVERSE_PROBABILITY_MENU_TITLE,
		    [UNPATCHED_ARP_BASS_PROBABILITY] = STRING_FOR_ARP_BASS_PROBABILITY_MENU_TITLE,
		    [UNPATCHED_ARP_SWAP_PROBABILITY] = STRING_FOR_ARP_SWAP_PROBABILITY_MENU_TITLE,
		    [UNPATCHED_ARP_GLIDE_PROBABILITY] = STRING_FOR_ARP_GLIDE_PROBABILITY_MENU_TITLE,
		    [UNPATCHED_ARP_CHORD_PROBABILITY] = STRING_FOR_ARP_CHORD_PROBABILITY_MENU_TITLE,
		    [UNPATCHED_ARP_RATCHET_PROBABILITY] = STRING_FOR_ARP_RATCHET_PROBABILITY_MENU_TITLE,
		    [UNPATCHED_ARP_SPREAD_GATE] = STRING_FOR_ARP_SPREAD_GATE_MENU_TITLE,
		    [UNPATCHED_ARP_SPREAD_OCTAVE] = STRING_FOR_ARP_SPREAD_OCTAVE_MENU_TITLE,
		    [UNPATCHED_SPREAD_VELOCITY] = STRING_FOR_SPREAD_VELOCITY_MENU_TITLE,
		};
		return l10n::get(NAMES[p]);
	}

	if (kind == Kind::EXPRESSION && p < kNumExpressionDimensions) {
		static l10n::String const NAMES[kNumExpressionDimensions] = {
		    [Expression::X_PITCH_BEND] = STRING_FOR_PITCH_BEND,
		    [Expression::Y_SLIDE_TIMBRE] = STRING_FOR_MOD_WHEEL,
		    [Expression::Z_PRESSURE] = STRING_FOR_CHANNEL_PRESSURE,
		};
		return l10n::get(NAMES[p]);
	}

	constexpr ParamType unc = UNPATCHED_NUM_SHARED;

	if (kind == Kind::UNPATCHED_SOUND && p < util::to_underlying(UNPATCHED_SOUND_MAX_NUM)) {
		using enum UnpatchedSound;
		static l10n::String const NAMES[UNPATCHED_SOUND_MAX_NUM - unc] = {
		    [UNPATCHED_PORTAMENTO - unc] = STRING_FOR_PORTAMENTO,
		};
		return l10n::get(NAMES[p - unc]);
	}

	if (kind == Kind::UNPATCHED_GLOBAL && p < UNPATCHED_GLOBAL_MAX_NUM) {
		using enum UnpatchedGlobal;

		static l10n::String const NAMES[UNPATCHED_GLOBAL_MAX_NUM - unc] = {
		    [UNPATCHED_MOD_FX_RATE - unc] = STRING_FOR_MOD_FX_RATE,
		    [UNPATCHED_MOD_FX_DEPTH - unc] = STRING_FOR_MOD_FX_DEPTH,
		    [UNPATCHED_DELAY_RATE - unc] = STRING_FOR_DELAY_RATE,
		    [UNPATCHED_DELAY_AMOUNT - unc] = STRING_FOR_DELAY_AMOUNT,
		    [UNPATCHED_ARP_RATE - unc] = STRING_FOR_ARP_RATE_MENU_TITLE,
		    [UNPATCHED_PAN - unc] = STRING_FOR_PAN,
		    [UNPATCHED_LPF_FREQ - unc] = STRING_FOR_LPF_FREQUENCY,
		    [UNPATCHED_LPF_RES - unc] = STRING_FOR_LPF_RESONANCE,
		    [UNPATCHED_LPF_MORPH - unc] = STRING_FOR_LPF_MORPH,
		    [UNPATCHED_HPF_FREQ - unc] = STRING_FOR_HPF_FREQUENCY,
		    [UNPATCHED_HPF_RES - unc] = STRING_FOR_HPF_RESONANCE,
		    [UNPATCHED_HPF_MORPH - unc] = STRING_FOR_HPF_MORPH,
		    [UNPATCHED_REVERB_SEND_AMOUNT - unc] = STRING_FOR_REVERB_AMOUNT,
		    [UNPATCHED_VOLUME - unc] = STRING_FOR_MASTER_LEVEL,
		    [UNPATCHED_SIDECHAIN_VOLUME - unc] = STRING_FOR_SIDECHAIN_LEVEL,
		    [UNPATCHED_PITCH_ADJUST - unc] = STRING_FOR_MASTER_PITCH,
		    [UNPATCHED_TEMPO - unc] = STRING_FOR_TEMPO,
		};
		return l10n::get(NAMES[p - unc]);
	}

	return l10n::get(STRING_FOR_NONE);
}

char const* getParamDisplayName(Kind kind, int32_t p, ModControllableAudio* modControllable) {
	using enum l10n::String;

	if (modControllable != nullptr) {
		if (kind == Kind::PATCHED) {
			if (char const* name = envelopeParamNameForMode(p, modControllable, false)) {
				return name;
			}
		}

		bool isLPFMorph = (kind == Kind::PATCHED && p == LOCAL_LPF_MORPH)
		                  || (kind == Kind::UNPATCHED_GLOBAL && p == UnpatchedGlobal::UNPATCHED_LPF_MORPH);
		bool isHPFMorph = (kind == Kind::PATCHED && p == LOCAL_HPF_MORPH)
		                  || (kind == Kind::UNPATCHED_GLOBAL && p == UnpatchedGlobal::UNPATCHED_HPF_MORPH);

		// The lowpass gate (only a sound's) repurposes both resonance (its cell's speed) and morph (its mode)
		if (kind == Kind::PATCHED && modControllable->lpfMode == FilterMode::LPG) {
			if (p == LOCAL_LPF_RESONANCE) {
				return l10n::get(STRING_FOR_LPG_SPEED);
			}
			if (p == LOCAL_LPF_MORPH) {
				return l10n::get(STRING_FOR_LPG_VCA);
			}
		}

		// The ladder filters repurpose morph, so they name it after what it actually does. The SVF modes really do
		// morph, and a filter which is off has no morph param at all, so both keep the default name.
		if (isLPFMorph) {
			if (dsp::filter::SpecificFilter(modControllable->lpfMode).getFamily()
			    == dsp::filter::FilterFamily::LP_LADDER) {
				return l10n::get(STRING_FOR_LPF_DRIVE);
			}
		}
		else if (isHPFMorph) {
			if (dsp::filter::SpecificFilter(modControllable->hpfMode).getFamily()
			    == dsp::filter::FilterFamily::HP_LADDER) {
				return l10n::get(STRING_FOR_HPF_FM);
			}
		}
	}

	return getParamDisplayName(kind, p);
}

bool paramNeedsLPF(ParamType p, bool fromAutomation) {
	switch (p) {

	// For many params, particularly volumes, we do want the param LPF if the user adjusted it,
	// so we don't get stepping, but if it's from step automation, we do want it to adjust instantly,
	// so the new step is instantly at the right volume
	case params::GLOBAL_VOLUME_POST_FX:
	case params::GLOBAL_VOLUME_POST_REVERB_SEND:
	case params::GLOBAL_REVERB_AMOUNT:
	case params::LOCAL_VOLUME:
	case params::LOCAL_PAN:
	case params::LOCAL_LPF_FREQ:
	case params::LOCAL_HPF_FREQ:
	case params::LOCAL_OSC_A_VOLUME:
	case params::LOCAL_OSC_B_VOLUME:
	case params::LOCAL_OSC_A_WAVE_INDEX:
	case params::LOCAL_OSC_B_WAVE_INDEX:
		return !fromAutomation;

	case params::LOCAL_MODULATOR_0_VOLUME:
	case params::LOCAL_MODULATOR_1_VOLUME:
	case params::LOCAL_MODULATOR_0_FEEDBACK:
	case params::LOCAL_MODULATOR_1_FEEDBACK:
	case params::LOCAL_CARRIER_0_FEEDBACK:
	case params::LOCAL_CARRIER_1_FEEDBACK:
	case params::GLOBAL_MOD_FX_DEPTH:
	case params::GLOBAL_DELAY_FEEDBACK:
		return true;

	default:
		return false;
	}
}

constexpr char const* paramNameForFileConst(Kind const kind, ParamType const param, bool forMidiFollowFile = false) {
	using enum Kind;
	if (kind == UNPATCHED_SOUND && param >= UNPATCHED_START + UNPATCHED_NUM_SHARED) {
		// Unpatched params just for Sounds
		switch (static_cast<UnpatchedSound>(param - UNPATCHED_START)) {
		case UNPATCHED_PORTAMENTO:
			return "portamento";

		default:
		    // Fall through to the other param kind handling
		    ;
		}
	}
	else if (kind == UNPATCHED_GLOBAL && param >= UNPATCHED_START + UNPATCHED_NUM_SHARED) {
		// Params for GlobalEffectable
		switch (static_cast<UnpatchedGlobal>(param - UNPATCHED_START)) {
		case UNPATCHED_MOD_FX_RATE:
			return "modFXRate";

		case UNPATCHED_MOD_FX_DEPTH:
			return "modFXDepth";

		case UNPATCHED_DELAY_RATE:
			return "delayRate";

		case UNPATCHED_DELAY_AMOUNT:
			return "delayFeedback";

		case UNPATCHED_ARP_RATE:
			return "arpRate";

		case UNPATCHED_PAN:
			return "pan";

		case UNPATCHED_LPF_FREQ:
			return "lpfFrequency";
		case UNPATCHED_LPF_RES:
			return "lpfResonance";
		case UNPATCHED_LPF_MORPH:
			return "lpfMorph";

		case UNPATCHED_HPF_FREQ:
			return "hpfFrequency";
		case UNPATCHED_HPF_MORPH:
			return "hpfMorph";
		case UNPATCHED_HPF_RES:
			return "hpfResonance";

		case UNPATCHED_REVERB_SEND_AMOUNT:
			return "reverbAmount";

		case UNPATCHED_VOLUME:
			if (forMidiFollowFile) {
				return "volumePostFX";
			}
			return "volume";

		case UNPATCHED_SIDECHAIN_VOLUME:
			return "sidechainCompressorVolume";

		case UNPATCHED_PITCH_ADJUST:
			if (forMidiFollowFile) {
				return "pitch";
			}
			return "pitchAdjust";

		// explicit fallthrough cases
		case UNPATCHED_TEMPO: // nothing, really?
		case UNPATCHED_GLOBAL_MAX_NUM:;
		}
	}

	else if (param >= UNPATCHED_START) {
		switch (static_cast<UnpatchedShared>(param - UNPATCHED_START)) {
		case UNPATCHED_STUTTER_RATE:
			return "stutterRate";

		case UNPATCHED_BASS:
			return "bass";

		case UNPATCHED_TREBLE:
			return "treble";

		case UNPATCHED_BASS_FREQ:
			return "bassFreq";

		case UNPATCHED_TREBLE_FREQ:
			return "trebleFreq";

		case UNPATCHED_SAMPLE_RATE_REDUCTION:
			return "sampleRateReduction";

		case UNPATCHED_BITCRUSHING:
			return "bitcrushAmount";

		case UNPATCHED_MOD_FX_OFFSET:
			return "modFXOffset";

		case UNPATCHED_MOD_FX_FEEDBACK:
			return "modFXFeedback";

		case UNPATCHED_SIDECHAIN_SHAPE:
			return "compressorShape";

		case UNPATCHED_COMPRESSOR_THRESHOLD:
			return "compressorThreshold";

		case UNPATCHED_SATURATION:
			return "saturation";

		case UNPATCHED_ARP_GATE:
			return "arpGate";

		case UNPATCHED_NOTE_PROBABILITY:
			return "noteProbability";

		case UNPATCHED_ARP_BASS_PROBABILITY:
			return "bassProbability";

		case UNPATCHED_ARP_SWAP_PROBABILITY:
			return "swapProbability";

		case UNPATCHED_ARP_GLIDE_PROBABILITY:
			return "glideProbability";

		case UNPATCHED_REVERSE_PROBABILITY:
			return "reverseProbability";

		case UNPATCHED_ARP_CHORD_POLYPHONY:
			return "chordPolyphony";

		case UNPATCHED_ARP_CHORD_PROBABILITY:
			return "chordProbability";

		case UNPATCHED_ARP_RATCHET_PROBABILITY:
			return "ratchetProbability";

		case UNPATCHED_ARP_RATCHET_AMOUNT:
			return "ratchetAmount";

		case UNPATCHED_ARP_SEQUENCE_LENGTH:
			return "sequenceLength";

		case UNPATCHED_ARP_RHYTHM:
			return "rhythm";

		case UNPATCHED_ARP_SPREAD_GATE:
			return "spreadGate";

		case UNPATCHED_ARP_SPREAD_OCTAVE:
			return "spreadOctave";

		case UNPATCHED_SPREAD_VELOCITY:
			return "spreadVelocity";

		case UNPATCHED_NUM_SHARED:
		    // Intentionally not handled
		    ;
		}
	}

	else if (param >= FIRST_GLOBAL && param <= GLOBAL_NONE) {
		// global patched params
		switch (static_cast<Global>(param)) {
		case GLOBAL_LFO_FREQ_1:
			return "lfo1Rate";

		case GLOBAL_LFO_FREQ_2:
			return "lfo3Rate";

		case GLOBAL_VOLUME_POST_FX:
			return "volumePostFX";

		case GLOBAL_VOLUME_POST_REVERB_SEND:
			return "volumePostReverbSend";

		case GLOBAL_DELAY_RATE:
			return "delayRate";

		case GLOBAL_DELAY_FEEDBACK:
			return "delayFeedback";

		case GLOBAL_REVERB_AMOUNT:
			return "reverbAmount";

		case GLOBAL_MOD_FX_RATE:
			return "modFXRate";

		case GLOBAL_MOD_FX_DEPTH:
			return "modFXDepth";

		case GLOBAL_ARP_RATE:
			return "arpRate";

		case GLOBAL_KEOS_LIMITER:
			return "keosLimiter";

		case GLOBAL_NONE:
		    // Intentionally not handled
		    ;
		}
	}
	else if (param <= util::to_underlying(LOCAL_LAST)) {
		// Local patched params
		switch (static_cast<Local>(param)) {
		case LOCAL_OSC_A_VOLUME:
			return "oscAVolume";

		case LOCAL_OSC_B_VOLUME:
			return "oscBVolume";

		case LOCAL_VOLUME:
			return "volume";

		case LOCAL_NOISE_VOLUME:
			return "noiseVolume";

		case LOCAL_OSC_A_PHASE_WIDTH:
			return "oscAPhaseWidth";

		case LOCAL_OSC_B_PHASE_WIDTH:
			return "oscBPhaseWidth";

		case LOCAL_OSC_A_WAVE_INDEX:
			return "oscAWavetablePosition";

		case LOCAL_OSC_B_WAVE_INDEX:
			return "oscBWavetablePosition";

		case LOCAL_MODULATOR_0_PHASE_WIDTH:
			return "modulator1PulseWidth";

		case LOCAL_MODULATOR_1_PHASE_WIDTH:
			return "modulator2PulseWidth";

		case LOCAL_LPF_RESONANCE:
			return "lpfResonance";

		case LOCAL_HPF_RESONANCE:
			return "hpfResonance";

		case LOCAL_PAN:
			return "pan";

		case LOCAL_MODULATOR_0_VOLUME:
			return "modulator1Volume";

		case LOCAL_MODULATOR_1_VOLUME:
			return "modulator2Volume";

		case LOCAL_LPF_FREQ:
			return "lpfFrequency";

		case LOCAL_LPF_MORPH:
			return "lpfMorph";

		case LOCAL_HPF_MORPH:
			return "hpfMorph";

		case LOCAL_PITCH_ADJUST:
			return "pitch";

		case LOCAL_OSC_A_PITCH_ADJUST:
			return "oscAPitch";

		case LOCAL_OSC_B_PITCH_ADJUST:
			return "oscBPitch";

		case LOCAL_MODULATOR_0_PITCH_ADJUST:
			return "modulator1Pitch";

		case LOCAL_MODULATOR_1_PITCH_ADJUST:
			return "modulator2Pitch";

		case LOCAL_HPF_FREQ:
			return "hpfFrequency";

		case LOCAL_LFO_LOCAL_FREQ_1:
			return "lfo2Rate";

		case LOCAL_LFO_LOCAL_FREQ_2:
			return "lfo4Rate";

		case LOCAL_ENV_0_ATTACK:
			return "env1Attack";
		case LOCAL_ENV_1_ATTACK:
			return "env2Attack";
		case LOCAL_ENV_2_ATTACK:
			return "env3Attack";
		case LOCAL_ENV_3_ATTACK:
			return "env4Attack";

		case LOCAL_ENV_0_DECAY:
			return "env1Decay";
		case LOCAL_ENV_1_DECAY:
			return "env2Decay";
		case LOCAL_ENV_2_DECAY:
			return "env3Decay";
		case LOCAL_ENV_3_DECAY:
			return "env4Decay";

		case LOCAL_ENV_0_SUSTAIN:
			return "env1Sustain";
		case LOCAL_ENV_1_SUSTAIN:
			return "env2Sustain";
		case LOCAL_ENV_2_SUSTAIN:
			return "env3Sustain";
		case LOCAL_ENV_3_SUSTAIN:
			return "env4Sustain";

		case LOCAL_ENV_0_RELEASE:
			return "env1Release";
		case LOCAL_ENV_1_RELEASE:
			return "env2Release";
		case LOCAL_ENV_2_RELEASE:
			return "env3Release";
		case LOCAL_ENV_3_RELEASE:
			return "env4Release";

		case LOCAL_MODULATOR_0_FEEDBACK:
			return "modulator1Feedback";

		case LOCAL_MODULATOR_1_FEEDBACK:
			return "modulator2Feedback";

		case LOCAL_CARRIER_0_FEEDBACK:
			return "carrier1Feedback";

		case LOCAL_CARRIER_1_FEEDBACK:
			return "carrier2Feedback";

		case LOCAL_FOLD:
			return "waveFold";

		case LOCAL_KEOS_SHAPE_A:
			return "keosShapeA";
		case LOCAL_KEOS_LEVEL_A:
			return "keosLevelA";
		case LOCAL_KEOS_UNISON_MIX:
			return "keosUnisonMix";
		case LOCAL_KEOS_UNISON_DETUNE:
			return "keosUnisonDetune";
		case LOCAL_KEOS_UNISON_HAAS:
			return "keosUnisonHaas";
		case LOCAL_KEOS_RING_AMT:
			return "keosRingAmt";
		case LOCAL_KEOS_RING_RATE:
			return "keosRingRate";
		case LOCAL_KEOS_SUB_SHAPE:
			return "keosSubShape";
		case LOCAL_KEOS_KEY_FOLLOW:
			return "keosKeyFollow";
		case LOCAL_KEOS_OCTAVE:
			return "keosOctave";
		case LOCAL_KEOS_UNI_DRIFT:
			return "keosUniDrift";
		case LOCAL_KEOS_UNI_OCT:
			return "keosUniOct";
		case LOCAL_KEOS_UNI_SHAPE:
			return "keosUniShape";
		case LOCAL_KEOS_ANALOG:
			return "keosAnalog";
		case LOCAL_KEOS_SUB_LEVEL:
			return "keosSubLevel";
		case LOCAL_KEOS_SUB_OCTAVE:
			return "keosSubOctave";
		case LOCAL_KEOS_FILTER_TYPE:
			return "keosFilterType";
		case LOCAL_KEOS_AIR_AMOUNT:
			return "keosAirAmount";
		case LOCAL_KEOS_AIR_TONE:
			return "keosAirTone";
		case LOCAL_KEOS_FOLD_A:
			return "keosFoldA";
		case LOCAL_KEOS_DRIVE_A:
			return "keosDriveA";
		case LOCAL_KEOS_CUTOFF:
			return "keosCutoff";
		case LOCAL_KEOS_RESONANCE:
			return "keosResonance";

		case LOCAL_LAST:
		    // Intentionally not handled
		    ;
		}
	}

	return "none";
}
char const* paramNameForFile(Kind const kind, ParamType const param, bool forMidiFollowFile) {
	return paramNameForFileConst(kind, param, forMidiFollowFile);
}
constexpr ParamType fileStringToParamConst(Kind kind, char const* name, bool allowPatched) {
	int32_t start = allowPatched ? 0 : UNPATCHED_START;
	for (int32_t p = start; p < kUnpatchedAndPatchedMaximum; ++p) {
		if (std::string_view(name) == paramNameForFileConst(kind, p)) {
			return p;
		}
	}

	if (std::string_view(name) == "range") {
		return util::to_underlying(PLACEHOLDER_RANGE); // For compatibility reading files from before V3.2.0
	}

	return util::to_underlying(GLOBAL_NONE);
}

namespace {
/// Whether a selection of kind @p kind names a patched param: itself, or a route to it
constexpr bool selectsPatchedParam(Kind kind, int32_t id) {
	return (kind == Kind::PATCHED || kind == Kind::PATCH_CABLE) && id != static_cast<int32_t>(kNoParamID);
}
} // namespace

char const* selectionNameForFile(Kind kind, int32_t id) {
	if (!selectsPatchedParam(kind, id)) {
		return nullptr;
	}
	const ParamType param = id & 0xFF;
	return param < kNumParams ? paramNameForFile(Kind::PATCHED, param) : nullptr;
}

int32_t selectionFromFile(Kind kind, int32_t id, char const* name) {
	if (!selectsPatchedParam(kind, id)) {
		return id;
	}
	ParamType param = id & 0xFF;
	if (name != nullptr) {
		const ParamType named = fileStringToParam(Kind::PATCHED, name, true);
		if (named >= kNumParams) {
			return id; // a name this firmware doesn't know: leave the number as it was
		}
		param = named;
	}
	// Saved before the modulators' pulse widths: everything from where they went in was 2 lower
	else if (param >= LOCAL_MODULATOR_0_PHASE_WIDTH && param + 2 < kNumParams) {
		param += 2;
	}
	return static_cast<int32_t>((static_cast<uint32_t>(id) & 0xFFFFFF00u) | param);
}

ParamType fileStringToParam(Kind kind, char const* name, bool allowPatched) {
	return fileStringToParamConst(kind, name, allowPatched);
}

namespace {
constexpr ParamType kSongTempo = UNPATCHED_START + UNPATCHED_TEMPO;

// The parameters a collection of this kind holds, offset as for paramKeyForFile().
constexpr std::pair<ParamType, ParamType> keyedParams(Kind kind) {
	if (kind == Kind::PATCHED) {
		return {0, kNumParams};
	}
	return {UNPATCHED_START, UNPATCHED_START
	                             + (kind == Kind::UNPATCHED_SOUND ? util::to_underlying(UNPATCHED_SOUND_MAX_NUM)
	                                                              : util::to_underlying(UNPATCHED_GLOBAL_MAX_NUM))};
}

constexpr char const* paramKeyForFileConst(Kind kind, ParamType param) {
	if (kind == Kind::UNPATCHED_GLOBAL && param == kSongTempo) {
		return "tempo";
	}
	return paramNameForFileConst(kind, param);
}

constexpr ParamType fileKeyToParamConst(Kind kind, char const* name) {
	if (kind == Kind::UNPATCHED_GLOBAL && std::string_view(name) == "tempo") {
		return kSongTempo;
	}
	ParamType param = fileStringToParamConst(kind, name, kind == Kind::PATCHED);
	auto [first, end] = keyedParams(kind);
	return (param >= first && param < end) ? param : util::to_underlying(GLOBAL_NONE);
}

// Songs key parameters by name, so each parameter a collection holds needs a name of its own.
constexpr bool keysIdentifyParams(Kind kind) {
	auto [first, end] = keyedParams(kind);
	for (ParamType param = first; param < end; ++param) {
		char const* key = paramKeyForFileConst(kind, param);
		if (std::string_view(key) == "none" || fileKeyToParamConst(kind, key) != param) {
			return false;
		}
	}
	return true;
}
static_assert(keysIdentifyParams(Kind::PATCHED));
static_assert(keysIdentifyParams(Kind::UNPATCHED_SOUND));
static_assert(keysIdentifyParams(Kind::UNPATCHED_GLOBAL));
} // namespace

char const* paramKeyForFile(Kind kind, ParamType param) {
	return paramKeyForFileConst(kind, param);
}
ParamType fileKeyToParam(Kind kind, char const* name) {
	return fileKeyToParamConst(kind, name);
}
uint32_t expressionParamFromShortcut(int x, int y) {
	if (x == 14 && y == 7) {
		return X_PITCH_BEND;
	}
	else if (x == 15 && y == 0) {
		return Z_PRESSURE;
	}
	else if (x == 15 && y == 7) {
		return Y_SLIDE_TIMBRE;
	}
	return kNoParamID;
}

constexpr bool validateParams() {
	bool m = true;
	Kind kind = Kind::UNPATCHED_SOUND;
	for (int32_t p = 0; p < kUnpatchedAndPatchedMaximum; ++p) {
		auto name = paramNameForFileConst(kind, p);
		auto paramFromName = fileStringToParamConst(kind, name, true);
		if (p != paramFromName && std::string_view(name) != "none") {
			m = false;
		}
	}
	kind = Kind::UNPATCHED_GLOBAL;
	for (int32_t p = UNPATCHED_START; p < kUnpatchedAndPatchedMaximum; ++p) {
		auto name = paramNameForFileConst(kind, p);
		auto paramFromName = fileStringToParamConst(kind, name, false);
		if (p != paramFromName && std::string_view(name) != "none") {
			m = false;
		}
	}
	return m;
}
static_assert(validateParams());
} // namespace deluge::modulation::params
