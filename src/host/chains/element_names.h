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
/// @brief The names a host chain's param element (a kit's `defaultParams` or `kitParams`, an audio track's or clip's,
/// the song's `songParams`) gives its params.

#include "host/chains/params.h"
#include "plugin/types/param_naming.h"

#include <array>

namespace deluge::host::chains {

/// @brief A global effectable element's param names, in its file's order: the flat attributes, the `delay`, `lpf`
/// and `hpf` groups, the equalizer, then the effects attributes it shares with a sound.
inline constexpr auto kElementNames = std::to_array<plugin::ParamElementName>({
    {.group = {}, .name = "reverbAmount", .id = param::kReverbAmount},
    {.group = {}, .name = "volume", .id = param::kVolume},
    {.group = {}, .name = "pan", .id = param::kPan},
    {.group = {}, .name = "pitchAdjust", .id = param::kPitchAdjust},
    {.group = {}, .name = "sidechainCompressorVolume", .id = param::kSidechainCompressorVolume},
    {.group = {}, .name = "sidechainCompressorShape", .id = param::kCompressorShape},
    {.group = {}, .name = "modFXDepth", .id = param::kModFXDepth},
    {.group = {}, .name = "modFXRate", .id = param::kModFXRate},
    {.group = {}, .name = "lpfMorph", .id = param::kLpfMorph},
    {.group = {}, .name = "hpfMorph", .id = param::kHpfMorph},
    {.group = {}, .name = "tempo", .id = param::kTempo},
    {.group = "delay", .name = "rate", .id = param::kDelayRate},
    {.group = "delay", .name = "feedback", .id = param::kDelayFeedback},
    {.group = "lpf", .name = "frequency", .id = param::kLpfFrequency},
    {.group = "lpf", .name = "resonance", .id = param::kLpfResonance},
    {.group = "hpf", .name = "frequency", .id = param::kHpfFrequency},
    {.group = "hpf", .name = "resonance", .id = param::kHpfResonance},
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

} // namespace deluge::host::chains
