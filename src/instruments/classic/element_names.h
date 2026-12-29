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

#include "plugin/types/param_naming.h"

import std;
import deluge.instruments.classic.params;

namespace deluge::instruments::classic {

/// @brief A sound element's param names, in its file's order: the two unpatched flat attributes, the patched flat
/// attributes, the four envelopes, the equalizer, then the effects attributes the sound shares with a host chain.
inline constexpr auto kElementNames = std::to_array<plugin::ParamElementName>({
    {.group = {}, .name = "portamento", .id = params::kPortamento},
    {.group = {}, .name = "compressorShape", .id = params::kCompressorShape},
    {.group = {}, .name = "oscAVolume", .id = params::kOscAVolume},
    {.group = {}, .name = "oscAPulseWidth", .id = params::kOscAPhaseWidth},
    {.group = {}, .name = "oscAWavetablePosition", .id = params::kOscAWavetablePosition},
    {.group = {}, .name = "oscBVolume", .id = params::kOscBVolume},
    {.group = {}, .name = "oscBPulseWidth", .id = params::kOscBPhaseWidth},
    {.group = {}, .name = "oscBWavetablePosition", .id = params::kOscBWavetablePosition},
    {.group = {}, .name = "noiseVolume", .id = params::kNoiseVolume},
    {.group = {}, .name = "volume", .id = params::kVolumePostFX},
    {.group = {}, .name = "pan", .id = params::kPan},
    {.group = {}, .name = "lpfFrequency", .id = params::kLpfFrequency},
    {.group = {}, .name = "lpfResonance", .id = params::kLpfResonance},
    {.group = {}, .name = "hpfFrequency", .id = params::kHpfFrequency},
    {.group = {}, .name = "hpfResonance", .id = params::kHpfResonance},
    {.group = {}, .name = "lfo1Rate", .id = params::kLfo1Rate},
    {.group = {}, .name = "lfo2Rate", .id = params::kLfo2Rate},
    {.group = {}, .name = "lfo3Rate", .id = params::kLfo3Rate},
    {.group = {}, .name = "lfo4Rate", .id = params::kLfo4Rate},
    {.group = {}, .name = "modulator1Amount", .id = params::kModulator1Volume},
    {.group = {}, .name = "modulator1Feedback", .id = params::kModulator1Feedback},
    {.group = {}, .name = "modulator2Amount", .id = params::kModulator2Volume},
    {.group = {}, .name = "modulator2Feedback", .id = params::kModulator2Feedback},
    {.group = {}, .name = "carrier1Feedback", .id = params::kCarrier1Feedback},
    {.group = {}, .name = "carrier2Feedback", .id = params::kCarrier2Feedback},
    {.group = {}, .name = "pitchAdjust", .id = params::kPitch},
    {.group = {}, .name = "oscAPitchAdjust", .id = params::kOscAPitch},
    {.group = {}, .name = "oscBPitchAdjust", .id = params::kOscBPitch},
    {.group = {}, .name = "mod1PitchAdjust", .id = params::kModulator1Pitch},
    {.group = {}, .name = "mod2PitchAdjust", .id = params::kModulator2Pitch},
    {.group = {}, .name = "modFXRate", .id = params::kModFXRate},
    {.group = {}, .name = "modFXDepth", .id = params::kModFXDepth},
    {.group = {}, .name = "delayRate", .id = params::kDelayRate},
    {.group = {}, .name = "delayFeedback", .id = params::kDelayFeedback},
    {.group = {}, .name = "reverbAmount", .id = params::kReverbAmount},
    {.group = {}, .name = "lpfMorph", .id = params::kLpfMorph},
    {.group = {}, .name = "hpfMorph", .id = params::kHpfMorph},
    {.group = {}, .name = "waveFold", .id = params::kWaveFold},
    {.group = {}, .name = "dx7Level", .id = params::kDx7Level},
    {.group = {}, .name = "dx7AmpMod", .id = params::kDx7AmpMod},
    {.group = {}, .name = "dx7PitchAdjust", .id = params::kDx7Pitch},
    {.group = "envelope1", .name = "attack", .id = params::kEnv1Attack},
    {.group = "envelope1", .name = "decay", .id = params::kEnv1Decay},
    {.group = "envelope1", .name = "sustain", .id = params::kEnv1Sustain},
    {.group = "envelope1", .name = "release", .id = params::kEnv1Release},
    {.group = "envelope2", .name = "attack", .id = params::kEnv2Attack},
    {.group = "envelope2", .name = "decay", .id = params::kEnv2Decay},
    {.group = "envelope2", .name = "sustain", .id = params::kEnv2Sustain},
    {.group = "envelope2", .name = "release", .id = params::kEnv2Release},
    {.group = "envelope3", .name = "attack", .id = params::kEnv3Attack},
    {.group = "envelope3", .name = "decay", .id = params::kEnv3Decay},
    {.group = "envelope3", .name = "sustain", .id = params::kEnv3Sustain},
    {.group = "envelope3", .name = "release", .id = params::kEnv3Release},
    {.group = "envelope4", .name = "attack", .id = params::kEnv4Attack},
    {.group = "envelope4", .name = "decay", .id = params::kEnv4Decay},
    {.group = "envelope4", .name = "sustain", .id = params::kEnv4Sustain},
    {.group = "envelope4", .name = "release", .id = params::kEnv4Release},
    {.group = "equalizer", .name = "bass", .id = params::kBass},
    {.group = "equalizer", .name = "treble", .id = params::kTreble},
    {.group = "equalizer", .name = "bassFrequency", .id = params::kBassFreq},
    {.group = "equalizer", .name = "trebleFrequency", .id = params::kTrebleFreq},
    {.group = {}, .name = "stutterRate", .id = params::kStutterRate},
    {.group = {}, .name = "sampleRateReduction", .id = params::kSampleRateReduction},
    {.group = {}, .name = "bitCrush", .id = params::kBitcrushAmount},
    {.group = {}, .name = "modFXOffset", .id = params::kModFXOffset},
    {.group = {}, .name = "modFXFeedback", .id = params::kModFXFeedback},
    {.group = {}, .name = "compressorThreshold", .id = params::kCompressorThreshold},
});

/// @brief The equalizer and the effects attributes a sound shares with a host chain: its last names, the order a
/// file writes the flat ones in (their value overrides' order).
inline constexpr std::span<const plugin::ParamElementName> kSharedEffectNames{kElementNames.end() - 10,
                                                                              kElementNames.end()};
static_assert(kSharedEffectNames.front().name == "bass" && kSharedEffectNames.back().name == "compressorThreshold");

} // namespace deluge::instruments::classic
