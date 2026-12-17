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
/// @brief A host chain's param element (`songParams`, a kit's or audio track's `defaultParams`, a kit clip's
/// `kitParams`, an audio clip's `params`) as a layered file holds it.

#include "host/chains/params.h"
#include "plugin/types/param.h"
#include "plugin/types/set_layout.h"

#include <array>
#include <string_view>

namespace deluge::host::chains {

namespace detail {
using Member = plugin::SetMember;
using Space = plugin::SetMember::Space;
using Rule = plugin::SetMember::Rule;

/// A flat param member written while held.
constexpr Member flat(std::string_view name, plugin::ParamId id) {
	return {.group = {}, .name = name, .id = id, .space = Space::Param, .rule = Rule::Held};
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

/// @brief A host chain's param element in its file's order: the global flat members, the shared effects' flat
/// members, the arp's members but its rate, the community members, the arp's rate, then the `delay`, `lpf`, `hpf` and
/// `equalizer` groups. The sidechain's volume is always written: a reader takes an absent one as offset 0, not as its
/// "off".
inline constexpr auto kGlobalLayout = std::to_array<plugin::SetMember>({
    detail::flat("reverbAmount", param::kReverbAmount),
    detail::flat("volume", param::kVolume),
    detail::flat("pan", param::kPan),
    detail::flat("pitchAdjust", param::kPitchAdjust),
    detail::flat("sidechainCompressorVolume", param::kSidechainCompressorVolume),
    detail::flat("sidechainCompressorShape", param::kCompressorShape),
    detail::flat("modFXDepth", param::kModFXDepth),
    detail::flat("modFXRate", param::kModFXRate),
    detail::flat("stutterRate", param::kStutterRate),
    detail::flat("sampleRateReduction", param::kSampleRateReduction),
    detail::flat("bitCrush", param::kBitcrushAmount),
    detail::flat("modFXOffset", param::kModFXOffset),
    detail::flat("modFXFeedback", param::kModFXFeedback),
    detail::flat("compressorThreshold", param::kCompressorThreshold),
    detail::at(detail::Space::ArpRows),
    detail::flat("lpfMorph", param::kLpfMorph),
    detail::flat("hpfMorph", param::kHpfMorph),
    detail::flat("tempo", param::kTempo),
    detail::at(detail::Space::ArpRate),
    detail::grouped("delay", "rate", param::kDelayRate),
    detail::grouped("delay", "feedback", param::kDelayFeedback),
    detail::grouped("lpf", "frequency", param::kLpfFrequency),
    detail::grouped("lpf", "resonance", param::kLpfResonance),
    detail::grouped("hpf", "frequency", param::kHpfFrequency),
    detail::grouped("hpf", "resonance", param::kHpfResonance),
    detail::grouped("equalizer", "bass", param::kBass),
    detail::grouped("equalizer", "treble", param::kTreble),
    detail::grouped("equalizer", "bassFrequency", param::kBassFreq),
    detail::grouped("equalizer", "trebleFrequency", param::kTrebleFreq),
});

} // namespace deluge::host::chains
