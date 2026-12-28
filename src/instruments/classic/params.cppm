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

module;

#include "effects/param_row.h"
#include "effects/params.h"
#include "plugin/types/param.h"
#include "plugin/types/param_mapping.h"

export module deluge.instruments.classic.params;

import std.compat;

export namespace deluge::instruments::classic::params {

// The ids of the Deluge instrument's params. Pinned forever by tests/unit/instruments/classic/params_spec.cpp: an id
// never changes, is never reused, and a new param appends.
constexpr plugin::ParamId kOscAVolume{0};
constexpr plugin::ParamId kOscBVolume{1};
constexpr plugin::ParamId kVolume{2};
constexpr plugin::ParamId kNoiseVolume{3};
constexpr plugin::ParamId kModulator1Volume{4};
constexpr plugin::ParamId kModulator2Volume{5};
constexpr plugin::ParamId kWaveFold{6};
constexpr plugin::ParamId kModulator1Feedback{7};
constexpr plugin::ParamId kModulator2Feedback{8};
constexpr plugin::ParamId kCarrier1Feedback{9};
constexpr plugin::ParamId kCarrier2Feedback{10};
constexpr plugin::ParamId kLpfResonance{11};
constexpr plugin::ParamId kHpfResonance{12};
constexpr plugin::ParamId kEnv1Sustain{13};
constexpr plugin::ParamId kEnv2Sustain{14};
constexpr plugin::ParamId kEnv3Sustain{15};
constexpr plugin::ParamId kEnv4Sustain{16};
constexpr plugin::ParamId kLpfMorph{17};
constexpr plugin::ParamId kHpfMorph{18};
constexpr plugin::ParamId kOscAPhaseWidth{19};
constexpr plugin::ParamId kOscBPhaseWidth{20};
constexpr plugin::ParamId kOscAWavetablePosition{21};
constexpr plugin::ParamId kOscBWavetablePosition{22};
constexpr plugin::ParamId kPan{23};
constexpr plugin::ParamId kLpfFrequency{24};
constexpr plugin::ParamId kPitch{25};
constexpr plugin::ParamId kOscAPitch{26};
constexpr plugin::ParamId kOscBPitch{27};
constexpr plugin::ParamId kModulator1Pitch{28};
constexpr plugin::ParamId kModulator2Pitch{29};
constexpr plugin::ParamId kHpfFrequency{30};
constexpr plugin::ParamId kLfo2Rate{31};
constexpr plugin::ParamId kLfo4Rate{32};
constexpr plugin::ParamId kEnv1Attack{33};
constexpr plugin::ParamId kEnv2Attack{34};
constexpr plugin::ParamId kEnv3Attack{35};
constexpr plugin::ParamId kEnv4Attack{36};
constexpr plugin::ParamId kEnv1Decay{37};
constexpr plugin::ParamId kEnv2Decay{38};
constexpr plugin::ParamId kEnv3Decay{39};
constexpr plugin::ParamId kEnv4Decay{40};
constexpr plugin::ParamId kEnv1Release{41};
constexpr plugin::ParamId kEnv2Release{42};
constexpr plugin::ParamId kEnv3Release{43};
constexpr plugin::ParamId kEnv4Release{44};
constexpr plugin::ParamId kVolumePostFX{45};
constexpr plugin::ParamId kVolumePostReverbSend{46};
constexpr plugin::ParamId kReverbAmount{47};
constexpr plugin::ParamId kModFXDepth{48};
constexpr plugin::ParamId kDelayFeedback{49};
constexpr plugin::ParamId kDelayRate{50};
constexpr plugin::ParamId kModFXRate{51};
constexpr plugin::ParamId kLfo1Rate{52};
constexpr plugin::ParamId kLfo3Rate{53};
constexpr plugin::ParamId kArpRate{54};
constexpr plugin::ParamId kDx7Level{55};  ///< The DX7's level (DX7 mode)
constexpr plugin::ParamId kDx7AmpMod{56}; ///< The DX7's amplitude modulation (DX7 mode)
constexpr plugin::ParamId kDx7Pitch{57};  ///< The DX7's pitch adjust (DX7 mode)
constexpr plugin::ParamId kStutterRate{90};
constexpr plugin::ParamId kBass{91};
constexpr plugin::ParamId kTreble{92};
constexpr plugin::ParamId kBassFreq{93};
constexpr plugin::ParamId kTrebleFreq{94};
constexpr plugin::ParamId kSampleRateReduction{95};
constexpr plugin::ParamId kBitcrushAmount{96};
constexpr plugin::ParamId kModFXOffset{97};
constexpr plugin::ParamId kModFXFeedback{98};
constexpr plugin::ParamId kCompressorShape{99};
constexpr plugin::ParamId kCompressorThreshold{100};
constexpr plugin::ParamId kPortamento{101};

/// @brief The first id of the params the runtime keeps unpatched (the sound's own effects, its portamento). Ids below
/// it are the runtime's patched params, numbered as the runtime numbers them.
constexpr uint32_t kUnpatchedFirstId = 90;

} // namespace deluge::instruments::classic::params

namespace deluge::instruments::classic::params::detail {
constexpr int32_t kMin = std::numeric_limits<int32_t>::min();
} // namespace deluge::instruments::classic::params::detail

export namespace deluge::instruments::classic::params {

/// @brief Every param the Deluge instrument has, in id order. An effect's row is its effect param (effects/params.h)
/// at the instrument's id, default and scope.
constexpr std::array<plugin::ParamInfo, 70> kParams{{
    {.id = kOscAVolume,
	 .file_name = "oscAVolume",
	 .scope = plugin::ParamScope::PerVoice,
	 .default_value = std::numeric_limits<int32_t>::max(),
	 .flags = plugin::ParamFlag::SmoothedUserOnly},
    {.id = kOscBVolume,
	 .file_name = "oscBVolume",
	 .scope = plugin::ParamScope::PerVoice,
	 .default_value = std::numeric_limits<int32_t>::max(),
	 .flags = plugin::ParamFlag::SmoothedUserOnly},
    {.id = kVolume,
	 .file_name = "volume",
	 .scope = plugin::ParamScope::PerVoice,
	 .flags = plugin::ParamFlag::SmoothedUserOnly},
    {.id = kNoiseVolume,
	 .file_name = "noiseVolume",
	 .scope = plugin::ParamScope::PerVoice,
	 .default_value = std::numeric_limits<int32_t>::min()},
    {.id = kModulator1Volume,
	 .file_name = "modulator1Volume",
	 .scope = plugin::ParamScope::PerVoice,
	 .default_value = std::numeric_limits<int32_t>::min(),
	 .flags = plugin::ParamFlag::Smoothed},
    {.id = kModulator2Volume,
	 .file_name = "modulator2Volume",
	 .scope = plugin::ParamScope::PerVoice,
	 .default_value = std::numeric_limits<int32_t>::min(),
	 .flags = plugin::ParamFlag::Smoothed},
    {.id = kWaveFold,
	 .file_name = "waveFold",
	 .scope = plugin::ParamScope::PerVoice,
	 .default_value = std::numeric_limits<int32_t>::min()},
    {.id = kModulator1Feedback,
	 .file_name = "modulator1Feedback",
	 .scope = plugin::ParamScope::PerVoice,
	 .default_value = std::numeric_limits<int32_t>::min(),
	 .flags = plugin::ParamFlag::Smoothed},
    {.id = kModulator2Feedback,
	 .file_name = "modulator2Feedback",
	 .scope = plugin::ParamScope::PerVoice,
	 .default_value = std::numeric_limits<int32_t>::min(),
	 .flags = plugin::ParamFlag::Smoothed},
    {.id = kCarrier1Feedback,
	 .file_name = "carrier1Feedback",
	 .scope = plugin::ParamScope::PerVoice,
	 .default_value = std::numeric_limits<int32_t>::min(),
	 .flags = plugin::ParamFlag::Smoothed},
    {.id = kCarrier2Feedback,
	 .file_name = "carrier2Feedback",
	 .scope = plugin::ParamScope::PerVoice,
	 .default_value = std::numeric_limits<int32_t>::min(),
	 .flags = plugin::ParamFlag::Smoothed},
    effects::row(kLpfResonance, effects::params::kLpfResonance, {.scope = plugin::ParamScope::PerVoice}),
    effects::row(kHpfResonance, effects::params::kHpfResonance,
	             {.default_value = detail::kMin, .scope = plugin::ParamScope::PerVoice}),
    {.id = kEnv1Sustain, .file_name = "env1Sustain", .scope = plugin::ParamScope::PerVoice},
    {.id = kEnv2Sustain, .file_name = "env2Sustain", .scope = plugin::ParamScope::PerVoice, .default_value = -23},
    {.id = kEnv3Sustain, .file_name = "env3Sustain", .scope = plugin::ParamScope::PerVoice},
    {.id = kEnv4Sustain, .file_name = "env4Sustain", .scope = plugin::ParamScope::PerVoice},
    effects::row(kLpfMorph, effects::params::kLpfMorph,
	             {.default_value = detail::kMin, .scope = plugin::ParamScope::PerVoice}),
    effects::row(kHpfMorph, effects::params::kHpfMorph,
	             {.default_value = detail::kMin, .scope = plugin::ParamScope::PerVoice}),
    {.id = kOscAPhaseWidth,
	 .file_name = "oscAPhaseWidth",
	 .scope = plugin::ParamScope::PerVoice,
	 .mapping = plugin::MappingKind::Unipolar},
    {.id = kOscBPhaseWidth,
	 .file_name = "oscBPhaseWidth",
	 .scope = plugin::ParamScope::PerVoice,
	 .mapping = plugin::MappingKind::Unipolar},
    {.id = kOscAWavetablePosition,
	 .file_name = "oscAWavetablePosition",
	 .scope = plugin::ParamScope::PerVoice,
	 .flags = plugin::ParamFlag::SmoothedUserOnly},
    {.id = kOscBWavetablePosition,
	 .file_name = "oscBWavetablePosition",
	 .scope = plugin::ParamScope::PerVoice,
	 .flags = plugin::ParamFlag::SmoothedUserOnly},
    {.id = kPan,
	 .file_name = "pan",
	 .scope = plugin::ParamScope::PerVoice,
	 .mapping = plugin::MappingKind::Pan,
	 .flags = plugin::ParamFlag::Centred | plugin::ParamFlag::MiddleDetent | plugin::ParamFlag::SmoothedUserOnly},
    effects::row(kLpfFrequency, effects::params::kLpfFrequency,
	             {.scope = plugin::ParamScope::PerVoice, .extra_flags = plugin::ParamFlag::SmoothedUserOnly}),
    {.id = kPitch,
	 .file_name = "pitch",
	 .scope = plugin::ParamScope::PerVoice,
	 .flags = plugin::ParamFlag::Centred | plugin::ParamFlag::MiddleDetent},
    {.id = kOscAPitch,
	 .file_name = "oscAPitch",
	 .scope = plugin::ParamScope::PerVoice,
	 .flags = plugin::ParamFlag::Centred | plugin::ParamFlag::MiddleDetent},
    {.id = kOscBPitch,
	 .file_name = "oscBPitch",
	 .scope = plugin::ParamScope::PerVoice,
	 .flags = plugin::ParamFlag::Centred | plugin::ParamFlag::MiddleDetent},
    {.id = kModulator1Pitch,
	 .file_name = "modulator1Pitch",
	 .scope = plugin::ParamScope::PerVoice,
	 .flags = plugin::ParamFlag::Centred | plugin::ParamFlag::MiddleDetent},
    {.id = kModulator2Pitch,
	 .file_name = "modulator2Pitch",
	 .scope = plugin::ParamScope::PerVoice,
	 .flags = plugin::ParamFlag::Centred | plugin::ParamFlag::MiddleDetent},
    effects::row(kHpfFrequency, effects::params::kHpfFrequency,
	             {.default_value = detail::kMin,
	              .scope = plugin::ParamScope::PerVoice,
	              .extra_flags = plugin::ParamFlag::SmoothedUserOnly}),
    {.id = kLfo2Rate, .file_name = "lfo2Rate", .scope = plugin::ParamScope::PerVoice},
    {.id = kLfo4Rate, .file_name = "lfo4Rate", .scope = plugin::ParamScope::PerVoice},
    {.id = kEnv1Attack, .file_name = "env1Attack", .scope = plugin::ParamScope::PerVoice},
    {.id = kEnv2Attack, .file_name = "env2Attack", .scope = plugin::ParamScope::PerVoice, .default_value = -429496748},
    {.id = kEnv3Attack, .file_name = "env3Attack", .scope = plugin::ParamScope::PerVoice},
    {.id = kEnv4Attack, .file_name = "env4Attack", .scope = plugin::ParamScope::PerVoice},
    {.id = kEnv1Decay, .file_name = "env1Decay", .scope = plugin::ParamScope::PerVoice},
    {.id = kEnv2Decay, .file_name = "env2Decay", .scope = plugin::ParamScope::PerVoice, .default_value = -429496748},
    {.id = kEnv3Decay, .file_name = "env3Decay", .scope = plugin::ParamScope::PerVoice},
    {.id = kEnv4Decay, .file_name = "env4Decay", .scope = plugin::ParamScope::PerVoice},
    {.id = kEnv1Release, .file_name = "env1Release", .scope = plugin::ParamScope::PerVoice},
    {.id = kEnv2Release,
	 .file_name = "env2Release",
	 .scope = plugin::ParamScope::PerVoice,
	 .default_value = -429496748},
    {.id = kEnv3Release, .file_name = "env3Release", .scope = plugin::ParamScope::PerVoice},
    {.id = kEnv4Release, .file_name = "env4Release", .scope = plugin::ParamScope::PerVoice},
    {.id = kVolumePostFX,
	 .file_name = "volumePostFX",
	 .default_value = 1288490152,
	 .flags = plugin::ParamFlag::SmoothedUserOnly},
    {.id = kVolumePostReverbSend, .file_name = "volumePostReverbSend", .flags = plugin::ParamFlag::SmoothedUserOnly},
    effects::row(kReverbAmount, effects::params::kReverbSend,
	             {.default_value = detail::kMin, .extra_flags = plugin::ParamFlag::SmoothedUserOnly}),
    effects::row(kModFXDepth, effects::params::kModFxDepth, {.extra_flags = plugin::ParamFlag::Smoothed}),
    effects::row(kDelayFeedback, effects::params::kDelayFeedback,
	             {.default_value = detail::kMin, .extra_flags = plugin::ParamFlag::Smoothed}),
    effects::row(kDelayRate, effects::params::kDelayRate),
    effects::row(kModFXRate, effects::params::kModFxRate),
    {.id = kLfo1Rate, .file_name = "lfo1Rate", .default_value = 429496702},
    {.id = kLfo3Rate, .file_name = "lfo3Rate", .default_value = 429496702},
    {.id = kArpRate, .file_name = "arpRate", .flags = plugin::ParamFlag::DestinationOnly},
    {.id = kDx7Level,
	 .file_name = "dx7Level",
	 .scope = plugin::ParamScope::PerVoice,
	 .default_value = std::numeric_limits<int32_t>::max(),
	 .flags = plugin::ParamFlag::SmoothedUserOnly},
    {.id = kDx7AmpMod,
	 .file_name = "dx7AmpMod",
	 .scope = plugin::ParamScope::PerVoice,
	 .mapping = plugin::MappingKind::Unipolar},
    {.id = kDx7Pitch,
	 .file_name = "dx7PitchAdjust",
	 .scope = plugin::ParamScope::PerVoice,
	 .flags = plugin::ParamFlag::Centred | plugin::ParamFlag::MiddleDetent},
    effects::row(kStutterRate, effects::params::kStutterRate),
    effects::row(kBass, effects::params::kBass),
    effects::row(kTreble, effects::params::kTreble),
    effects::row(kBassFreq, effects::params::kBassFrequency),
    effects::row(kTrebleFreq, effects::params::kTrebleFrequency),
    effects::row(kSampleRateReduction, effects::params::kSampleRateReduction, {.default_value = detail::kMin}),
    effects::row(kBitcrushAmount, effects::params::kBitcrushAmount, {.default_value = detail::kMin}),
    effects::row(kModFXOffset, effects::params::kModFxOffset),
    effects::row(kModFXFeedback, effects::params::kModFxFeedback),
    effects::row(kCompressorShape, effects::params::kSidechainShape, {.default_value = -601295438}),
    effects::row(kCompressorThreshold, effects::params::kCompressorThreshold),
    {.id = kPortamento, .file_name = "portamento", .default_value = std::numeric_limits<int32_t>::min()},
}};

/// @brief The EQ's ids, in its param order (effects::params::kEqualizerParams).
constexpr std::array<plugin::ParamId, 4> kEqIds{kBass, kTreble, kBassFreq, kTrebleFreq};
/// @brief The bitcrush's ids, in its param order (effects::params::kBitcrushParams).
constexpr std::array<plugin::ParamId, 2> kBitcrushIds{kBitcrushAmount, kSampleRateReduction};

static_assert(effects::built_from(kParams, kEqIds, effects::params::kEqualizerParams));
static_assert(effects::built_from(kParams, kBitcrushIds, effects::params::kBitcrushParams));

/// @brief The two runs of ids the instrument's params are stored in: its patched params, then its unpatched ones.
constexpr std::array<plugin::ParamBlock, 2> kParamBlocks{{
    {.first = plugin::ParamId{0}, .count = 58},
    {.first = plugin::ParamId{kUnpatchedFirstId}, .count = 12},
}};

/// @brief Which of the runtime's two param sets holds a param.
enum class RuntimeSet : uint8_t { Patched, Unpatched };

/// @brief Where the runtime keeps a param: its set and its index there.
struct RuntimeSlot {
	RuntimeSet set{RuntimeSet::Patched};
	uint8_t index{0};
	[[nodiscard]] constexpr bool operator==(const RuntimeSlot&) const = default;
};

} // namespace deluge::instruments::classic::params

namespace deluge::instruments::classic::params::detail {
/// The first sound-wide patched id; the per-voice ones before it keep their own index in the runtime.
constexpr uint32_t kSoundWideFirstId = kVolumePostFX.value;
/// The DX7's ids, which the runtime keeps after the per-voice params above and before the sound-wide ones.
constexpr uint32_t kDx7FirstId = kDx7Level.value;
constexpr uint32_t kDx7Count = 3;
} // namespace deluge::instruments::classic::params::detail

export namespace deluge::instruments::classic::params {

/// @brief Where the runtime keeps the param @p id, or nullopt when the instrument has no such param. This map is
/// the only way the runtime's numbering may change.
///
/// The runtime keeps the per-voice params first: ids 0-44 at their own index, the DX7's (55-57) after them, then the
/// sound-wide ones (45-54) three on. The unpatched params are kept from @c kUnpatchedFirstId on.
/// @param id A param id.
/// @return The runtime slot, or nullopt.
[[nodiscard]] constexpr std::optional<RuntimeSlot> runtime_slot(plugin::ParamId id) {
	if (kParamBlocks[0].contains(id)) {
		uint32_t index = id.value;
		if (id.value >= detail::kDx7FirstId) {
			index = id.value - detail::kDx7FirstId + detail::kSoundWideFirstId;
		}
		else if (id.value >= detail::kSoundWideFirstId) {
			index = id.value + detail::kDx7Count;
		}
		return RuntimeSlot{.set = RuntimeSet::Patched, .index = static_cast<uint8_t>(index)};
	}
	if (kParamBlocks[1].contains(id)) {
		return RuntimeSlot{.set = RuntimeSet::Unpatched, .index = static_cast<uint8_t>(id.value - kUnpatchedFirstId)};
	}
	return std::nullopt;
}

/// @brief The id of the param the runtime keeps at @p slot: the inverse of @c runtime_slot.
/// @param slot A runtime slot.
/// @return The param's id.
[[nodiscard]] constexpr plugin::ParamId param_id(RuntimeSlot slot) {
	if (slot.set == RuntimeSet::Unpatched) {
		return plugin::ParamId{kUnpatchedFirstId + slot.index};
	}
	if (slot.index < detail::kSoundWideFirstId) {
		return plugin::ParamId{slot.index};
	}
	if (slot.index < detail::kSoundWideFirstId + detail::kDx7Count) {
		return plugin::ParamId{slot.index - detail::kSoundWideFirstId + detail::kDx7FirstId};
	}
	return plugin::ParamId{slot.index - detail::kDx7Count};
}

/// @brief Whether @p id is a param of the whole sound (its row's scope), not of each voice.
/// @param id A param id of the instrument.
/// @return True for a sound-wide row; false for a per-voice one and for an id with no row.
[[nodiscard]] constexpr bool is_sound_wide(plugin::ParamId id) {
	const plugin::ParamInfo* row = plugin::find_param(kParams, id);
	return row != nullptr && row->scope == plugin::ParamScope::PerSound;
}

/// @brief The index the runtime's packed words name the param @p id by: a cable word's destination byte, a mod
/// knob's flat index. A patched param is named by its runtime index, any other value (an unpatched param's id, the
/// unknown destination) as it is, so the map is one to one on every byte.
/// @param id A param id, or a value no param has.
/// @return The flat index.
[[nodiscard]] constexpr uint32_t flat_index(plugin::ParamId id) {
	const std::optional<RuntimeSlot> slot = runtime_slot(id);
	return slot && slot->set == RuntimeSet::Patched ? slot->index : id.value;
}

/// @brief The id the runtime's packed words name by the flat index @p flat: the inverse of @c flat_index.
/// @param flat A cable word's destination byte or a mod knob's flat index.
/// @return The param's id, or @p flat as it is where no patched param has that index.
[[nodiscard]] constexpr plugin::ParamId flat_param_id(uint32_t flat) {
	return flat < kParamBlocks[0].count
	           ? param_id(RuntimeSlot{.set = RuntimeSet::Patched, .index = static_cast<uint8_t>(flat)})
			   : plugin::ParamId{flat};
}

} // namespace deluge::instruments::classic::params

namespace deluge::instruments::classic::params::detail {
/// Whether the map is one to one on the patched block and keeps every per-voice row before every sound-wide one.
consteval bool runtime_order_holds() {
	const std::optional<RuntimeSlot> first = runtime_slot(kVolumePostFX);
	if (!first) {
		return false;
	}
	const uint32_t first_sound_wide = first->index;
	for (const plugin::ParamInfo& row : kParams) {
		const std::optional<RuntimeSlot> slot = runtime_slot(row.id);
		if (!slot || param_id(*slot) != row.id) {
			return false;
		}
		if (slot->set == RuntimeSet::Patched
		    && (slot->index < first_sound_wide) != (row.scope == plugin::ParamScope::PerVoice)) {
			return false;
		}
	}
	for (uint32_t flat = 0; flat < 256; ++flat) {
		if (flat_index(flat_param_id(flat)) != flat) {
			return false;
		}
	}
	return true;
}
} // namespace deluge::instruments::classic::params::detail

export namespace deluge::instruments::classic::params {

static_assert(detail::runtime_order_holds());

static_assert(kParams.size() == kParamBlocks[0].count + kParamBlocks[1].count);

/// @brief The first of the sound's global patched params in the runtime's order, which keeps the per-voice ones before
/// it; whether a param is sound-wide is its row's scope (@c is_sound_wide).
constexpr plugin::ParamId kFirstGlobalParam = kVolumePostFX;

/// @brief The index the runtime keeps the constant param @p id at within its set (@c runtime_slot). An id of no block
/// does not compile.
/// @param id A param id of the instrument.
/// @return The index in its runtime set.
[[nodiscard]] consteval uint8_t runtime_index(plugin::ParamId id) {
	const std::optional<RuntimeSlot> slot = runtime_slot(id);
	if (!slot) {
		std::unreachable();
	}
	return slot->index;
}

/// @brief Is the param @p id one of the sound's patched params: the ones a cable reaches and a source pad patches?
/// @param id A param id of the instrument.
/// @return True for an id of the patched block.
[[nodiscard]] constexpr bool is_patched(plugin::ParamId id) {
	return kParamBlocks[0].contains(id);
}

/// @brief Does the instrument's param @p id swing both ways around a middle value: is its row flagged
/// @c ParamFlag::Centred? A cable's depth is no row; its owner asks @c is_cable_depth first.
/// @param id A param id of the instrument.
/// @return True for a bipolar param.
[[nodiscard]] constexpr bool is_bipolar(plugin::ParamId id) {
	const plugin::ParamInfo* row = plugin::find_param(kParams, id);
	return row != nullptr && row->flags.has(plugin::ParamFlag::Centred);
}

/// @brief Is the instrument's param @p id the stutter rate?
/// @param id A param id of the instrument.
/// @return True for the sound's stutter rate.
[[nodiscard]] constexpr bool is_stutter_rate(plugin::ParamId id) {
	return kParamBlocks[1].contains(id) && id == kStutterRate;
}

} // namespace deluge::instruments::classic::params
