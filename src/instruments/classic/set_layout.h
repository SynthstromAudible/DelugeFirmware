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

/// @file
/// @brief A sound's param element (`soundParams`, `defaultParams`, a kit row's `soundParams`) as a layered file holds
/// it.

#include "plugin/types/param.h"
#include "plugin/types/set_layout.h"

import std;
import deluge.instruments.classic.params;

namespace deluge::instruments::classic {

namespace detail {
using Member = plugin::SetMember;
using Space = plugin::SetMember::Space;
using Rule = plugin::SetMember::Rule;

/// A flat param member written while held.
constexpr Member held(std::string_view name, plugin::ParamId id) {
	return {.group = {}, .name = name, .id = id, .space = Space::Param, .rule = Rule::Held};
}
/// A flat param member written while held and live in the sound's synth mode.
constexpr Member live(std::string_view name, plugin::ParamId id) {
	return {.group = {}, .name = name, .id = id, .space = Space::Param, .rule = Rule::Live};
}
/// A member of @p group written while held.
constexpr Member grouped(std::string_view group, std::string_view name, plugin::ParamId id) {
	return {.group = group, .name = name, .id = id, .space = Space::Param, .rule = Rule::Held};
}
/// Where the element holds @p space's members.
constexpr Member at(Space space) {
	return {.group = {}, .name = {}, .id = {}, .space = space, .rule = Rule::Held};
}
} // namespace detail

/// @brief A sound's param element in its file's order: the two unpatched flat members, the patched flat members of the
/// playing engines, the arp's rate, the shared effects' flat members, the arp's other members, the community members,
/// the four envelopes, the cables, then the equalizer.
inline constexpr auto kSoundLayout = std::to_array<plugin::SetMember>({
    detail::held("portamento", params::kPortamento),
    detail::held("compressorShape", params::kCompressorShape),
    detail::live("oscAVolume", params::kOscAVolume),
    detail::live("oscAPulseWidth", params::kOscAPhaseWidth),
    detail::live("oscAWavetablePosition", params::kOscAWavetablePosition),
    detail::live("oscBVolume", params::kOscBVolume),
    detail::live("oscBPulseWidth", params::kOscBPhaseWidth),
    detail::live("oscBWavetablePosition", params::kOscBWavetablePosition),
    detail::live("noiseVolume", params::kNoiseVolume),
    detail::live("volume", params::kVolumePostFX),
    detail::live("pan", params::kPan),
    detail::live("lpfFrequency", params::kLpfFrequency),
    detail::live("lpfResonance", params::kLpfResonance),
    detail::live("hpfFrequency", params::kHpfFrequency),
    detail::live("hpfResonance", params::kHpfResonance),
    detail::live("lfo1Rate", params::kLfo1Rate),
    detail::live("lfo2Rate", params::kLfo2Rate),
    detail::live("lfo3Rate", params::kLfo3Rate),
    detail::live("lfo4Rate", params::kLfo4Rate),
    detail::live("modulator1Amount", params::kModulator1Volume),
    detail::live("modulator1Feedback", params::kModulator1Feedback),
    detail::live("modulator2Amount", params::kModulator2Volume),
    detail::live("modulator2Feedback", params::kModulator2Feedback),
    detail::live("carrier1Feedback", params::kCarrier1Feedback),
    detail::live("carrier2Feedback", params::kCarrier2Feedback),
    detail::live("pitchAdjust", params::kPitch),
    detail::live("oscAPitchAdjust", params::kOscAPitch),
    detail::live("oscBPitchAdjust", params::kOscBPitch),
    detail::live("mod1PitchAdjust", params::kModulator1Pitch),
    detail::live("mod2PitchAdjust", params::kModulator2Pitch),
    detail::live("modFXRate", params::kModFXRate),
    detail::live("modFXDepth", params::kModFXDepth),
    detail::live("delayRate", params::kDelayRate),
    detail::live("delayFeedback", params::kDelayFeedback),
    detail::live("reverbAmount", params::kReverbAmount),
    detail::at(detail::Space::ArpRate),
    detail::held("stutterRate", params::kStutterRate),
    detail::held("sampleRateReduction", params::kSampleRateReduction),
    detail::held("bitCrush", params::kBitcrushAmount),
    detail::held("modFXOffset", params::kModFXOffset),
    detail::held("modFXFeedback", params::kModFXFeedback),
    detail::held("compressorThreshold", params::kCompressorThreshold),
    detail::at(detail::Space::ArpRows),
    detail::live("lpfMorph", params::kLpfMorph),
    detail::live("hpfMorph", params::kHpfMorph),
    detail::live("waveFold", params::kWaveFold),
    detail::live("dx7Level", params::kDx7Level),
    detail::live("dx7AmpMod", params::kDx7AmpMod),
    detail::live("dx7PitchAdjust", params::kDx7Pitch),
    detail::grouped("envelope1", "attack", params::kEnv1Attack),
    detail::grouped("envelope1", "decay", params::kEnv1Decay),
    detail::grouped("envelope1", "sustain", params::kEnv1Sustain),
    detail::grouped("envelope1", "release", params::kEnv1Release),
    detail::grouped("envelope2", "attack", params::kEnv2Attack),
    detail::grouped("envelope2", "decay", params::kEnv2Decay),
    detail::grouped("envelope2", "sustain", params::kEnv2Sustain),
    detail::grouped("envelope2", "release", params::kEnv2Release),
    detail::grouped("envelope3", "attack", params::kEnv3Attack),
    detail::grouped("envelope3", "decay", params::kEnv3Decay),
    detail::grouped("envelope3", "sustain", params::kEnv3Sustain),
    detail::grouped("envelope3", "release", params::kEnv3Release),
    detail::grouped("envelope4", "attack", params::kEnv4Attack),
    detail::grouped("envelope4", "decay", params::kEnv4Decay),
    detail::grouped("envelope4", "sustain", params::kEnv4Sustain),
    detail::grouped("envelope4", "release", params::kEnv4Release),
    detail::at(detail::Space::Cables),
    detail::grouped("equalizer", "bass", params::kBass),
    detail::grouped("equalizer", "treble", params::kTreble),
    detail::grouped("equalizer", "bassFrequency", params::kBassFreq),
    detail::grouped("equalizer", "trebleFrequency", params::kTrebleFreq),
});

} // namespace deluge::instruments::classic
