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
/// @brief The names a sound's param element (`defaultParams`, a clip's or kit row's `soundParams`) gives its params.

#include "instruments/classic/params.h"
#include "plugin/types/param_naming.h"

#include <array>
#include <span>

namespace deluge::instruments::classic {

/// @brief A sound element's param names, in its file's order: the two unpatched flat attributes, the patched flat
/// attributes, the four envelopes, the equalizer, then the effects attributes the sound shares with a host chain.
inline constexpr auto kElementNames = std::to_array<plugin::ParamElementName>({
    {.group = {}, .name = "portamento", .id = param::kPortamento},
    {.group = {}, .name = "compressorShape", .id = param::kCompressorShape},
    {.group = {}, .name = "oscAVolume", .id = param::kOscAVolume},
    {.group = {}, .name = "oscAPulseWidth", .id = param::kOscAPhaseWidth},
    {.group = {}, .name = "oscAWavetablePosition", .id = param::kOscAWavetablePosition},
    {.group = {}, .name = "oscBVolume", .id = param::kOscBVolume},
    {.group = {}, .name = "oscBPulseWidth", .id = param::kOscBPhaseWidth},
    {.group = {}, .name = "oscBWavetablePosition", .id = param::kOscBWavetablePosition},
    {.group = {}, .name = "noiseVolume", .id = param::kNoiseVolume},
    {.group = {}, .name = "volume", .id = param::kVolumePostFX},
    {.group = {}, .name = "pan", .id = param::kPan},
    {.group = {}, .name = "lpfFrequency", .id = param::kLpfFrequency},
    {.group = {}, .name = "lpfResonance", .id = param::kLpfResonance},
    {.group = {}, .name = "hpfFrequency", .id = param::kHpfFrequency},
    {.group = {}, .name = "hpfResonance", .id = param::kHpfResonance},
    {.group = {}, .name = "lfo1Rate", .id = param::kLfo1Rate},
    {.group = {}, .name = "lfo2Rate", .id = param::kLfo2Rate},
    {.group = {}, .name = "lfo3Rate", .id = param::kLfo3Rate},
    {.group = {}, .name = "lfo4Rate", .id = param::kLfo4Rate},
    {.group = {}, .name = "modulator1Amount", .id = param::kModulator1Volume},
    {.group = {}, .name = "modulator1Feedback", .id = param::kModulator1Feedback},
    {.group = {}, .name = "modulator2Amount", .id = param::kModulator2Volume},
    {.group = {}, .name = "modulator2Feedback", .id = param::kModulator2Feedback},
    {.group = {}, .name = "carrier1Feedback", .id = param::kCarrier1Feedback},
    {.group = {}, .name = "carrier2Feedback", .id = param::kCarrier2Feedback},
    {.group = {}, .name = "pitchAdjust", .id = param::kPitch},
    {.group = {}, .name = "oscAPitchAdjust", .id = param::kOscAPitch},
    {.group = {}, .name = "oscBPitchAdjust", .id = param::kOscBPitch},
    {.group = {}, .name = "mod1PitchAdjust", .id = param::kModulator1Pitch},
    {.group = {}, .name = "mod2PitchAdjust", .id = param::kModulator2Pitch},
    {.group = {}, .name = "modFXRate", .id = param::kModFXRate},
    {.group = {}, .name = "modFXDepth", .id = param::kModFXDepth},
    {.group = {}, .name = "delayRate", .id = param::kDelayRate},
    {.group = {}, .name = "delayFeedback", .id = param::kDelayFeedback},
    {.group = {}, .name = "reverbAmount", .id = param::kReverbAmount},
    {.group = {}, .name = "lpfMorph", .id = param::kLpfMorph},
    {.group = {}, .name = "hpfMorph", .id = param::kHpfMorph},
    {.group = {}, .name = "waveFold", .id = param::kWaveFold},
    {.group = {}, .name = "dx7Level", .id = param::kDx7Level},
    {.group = {}, .name = "dx7AmpMod", .id = param::kDx7AmpMod},
    {.group = {}, .name = "dx7PitchAdjust", .id = param::kDx7Pitch},
    {.group = "envelope1", .name = "attack", .id = param::kEnv1Attack},
    {.group = "envelope1", .name = "decay", .id = param::kEnv1Decay},
    {.group = "envelope1", .name = "sustain", .id = param::kEnv1Sustain},
    {.group = "envelope1", .name = "release", .id = param::kEnv1Release},
    {.group = "envelope2", .name = "attack", .id = param::kEnv2Attack},
    {.group = "envelope2", .name = "decay", .id = param::kEnv2Decay},
    {.group = "envelope2", .name = "sustain", .id = param::kEnv2Sustain},
    {.group = "envelope2", .name = "release", .id = param::kEnv2Release},
    {.group = "envelope3", .name = "attack", .id = param::kEnv3Attack},
    {.group = "envelope3", .name = "decay", .id = param::kEnv3Decay},
    {.group = "envelope3", .name = "sustain", .id = param::kEnv3Sustain},
    {.group = "envelope3", .name = "release", .id = param::kEnv3Release},
    {.group = "envelope4", .name = "attack", .id = param::kEnv4Attack},
    {.group = "envelope4", .name = "decay", .id = param::kEnv4Decay},
    {.group = "envelope4", .name = "sustain", .id = param::kEnv4Sustain},
    {.group = "envelope4", .name = "release", .id = param::kEnv4Release},
    {.group = "equalizer", .name = "bass", .id = param::kBass},
    {.group = "equalizer", .name = "treble", .id = param::kTreble},
    {.group = "equalizer", .name = "bassFrequency", .id = param::kBassFreq},
    {.group = "equalizer", .name = "trebleFrequency", .id = param::kTrebleFreq},
    {.group = {}, .name = "stutterRate", .id = param::kStutterRate},
    {.group = {}, .name = "sampleRateReduction", .id = param::kSampleRateReduction},
    {.group = {}, .name = "bitCrush", .id = param::kBitcrushAmount},
    {.group = {}, .name = "modFXOffset", .id = param::kModFXOffset},
    {.group = {}, .name = "modFXFeedback", .id = param::kModFXFeedback},
    {.group = {}, .name = "compressorThreshold", .id = param::kCompressorThreshold},
});

/// @brief The equalizer and the effects attributes a sound shares with a host chain: its last names, the order a
/// file writes the flat ones in (their value overrides' order).
inline constexpr std::span<const plugin::ParamElementName> kSharedEffectNames{kElementNames.end() - 10,
                                                                              kElementNames.end()};
static_assert(kSharedEffectNames.front().name == "bass" && kSharedEffectNames.back().name == "compressorThreshold");

} // namespace deluge::instruments::classic
