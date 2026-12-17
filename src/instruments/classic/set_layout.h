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

#include "instruments/classic/params.h"
#include "plugin/types/param.h"
#include "plugin/types/set_layout.h"

#include <array>
#include <string_view>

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
    detail::held("portamento", param::kPortamento),
    detail::held("compressorShape", param::kCompressorShape),
    detail::live("oscAVolume", param::kOscAVolume),
    detail::live("oscAPulseWidth", param::kOscAPhaseWidth),
    detail::live("oscAWavetablePosition", param::kOscAWavetablePosition),
    detail::live("oscBVolume", param::kOscBVolume),
    detail::live("oscBPulseWidth", param::kOscBPhaseWidth),
    detail::live("oscBWavetablePosition", param::kOscBWavetablePosition),
    detail::live("noiseVolume", param::kNoiseVolume),
    detail::live("volume", param::kVolumePostFX),
    detail::live("pan", param::kPan),
    detail::live("lpfFrequency", param::kLpfFrequency),
    detail::live("lpfResonance", param::kLpfResonance),
    detail::live("hpfFrequency", param::kHpfFrequency),
    detail::live("hpfResonance", param::kHpfResonance),
    detail::live("lfo1Rate", param::kLfo1Rate),
    detail::live("lfo2Rate", param::kLfo2Rate),
    detail::live("lfo3Rate", param::kLfo3Rate),
    detail::live("lfo4Rate", param::kLfo4Rate),
    detail::live("modulator1Amount", param::kModulator1Volume),
    detail::live("modulator1Feedback", param::kModulator1Feedback),
    detail::live("modulator2Amount", param::kModulator2Volume),
    detail::live("modulator2Feedback", param::kModulator2Feedback),
    detail::live("carrier1Feedback", param::kCarrier1Feedback),
    detail::live("carrier2Feedback", param::kCarrier2Feedback),
    detail::live("pitchAdjust", param::kPitch),
    detail::live("oscAPitchAdjust", param::kOscAPitch),
    detail::live("oscBPitchAdjust", param::kOscBPitch),
    detail::live("mod1PitchAdjust", param::kModulator1Pitch),
    detail::live("mod2PitchAdjust", param::kModulator2Pitch),
    detail::live("modFXRate", param::kModFXRate),
    detail::live("modFXDepth", param::kModFXDepth),
    detail::live("delayRate", param::kDelayRate),
    detail::live("delayFeedback", param::kDelayFeedback),
    detail::live("reverbAmount", param::kReverbAmount),
    detail::at(detail::Space::ArpRate),
    detail::held("stutterRate", param::kStutterRate),
    detail::held("sampleRateReduction", param::kSampleRateReduction),
    detail::held("bitCrush", param::kBitcrushAmount),
    detail::held("modFXOffset", param::kModFXOffset),
    detail::held("modFXFeedback", param::kModFXFeedback),
    detail::held("compressorThreshold", param::kCompressorThreshold),
    detail::at(detail::Space::ArpRows),
    detail::live("lpfMorph", param::kLpfMorph),
    detail::live("hpfMorph", param::kHpfMorph),
    detail::live("waveFold", param::kWaveFold),
    detail::live("dx7Level", param::kDx7Level),
    detail::live("dx7AmpMod", param::kDx7AmpMod),
    detail::live("dx7PitchAdjust", param::kDx7Pitch),
    detail::grouped("envelope1", "attack", param::kEnv1Attack),
    detail::grouped("envelope1", "decay", param::kEnv1Decay),
    detail::grouped("envelope1", "sustain", param::kEnv1Sustain),
    detail::grouped("envelope1", "release", param::kEnv1Release),
    detail::grouped("envelope2", "attack", param::kEnv2Attack),
    detail::grouped("envelope2", "decay", param::kEnv2Decay),
    detail::grouped("envelope2", "sustain", param::kEnv2Sustain),
    detail::grouped("envelope2", "release", param::kEnv2Release),
    detail::grouped("envelope3", "attack", param::kEnv3Attack),
    detail::grouped("envelope3", "decay", param::kEnv3Decay),
    detail::grouped("envelope3", "sustain", param::kEnv3Sustain),
    detail::grouped("envelope3", "release", param::kEnv3Release),
    detail::grouped("envelope4", "attack", param::kEnv4Attack),
    detail::grouped("envelope4", "decay", param::kEnv4Decay),
    detail::grouped("envelope4", "sustain", param::kEnv4Sustain),
    detail::grouped("envelope4", "release", param::kEnv4Release),
    detail::at(detail::Space::Cables),
    detail::grouped("equalizer", "bass", param::kBass),
    detail::grouped("equalizer", "treble", param::kTreble),
    detail::grouped("equalizer", "bassFrequency", param::kBassFreq),
    detail::grouped("equalizer", "trebleFrequency", param::kTrebleFreq),
});

} // namespace deluge::instruments::classic
