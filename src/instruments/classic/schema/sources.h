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
/// @brief The synth records a classic sound's node composes, by schema: a pitch, a slot and its sources, the engines,
/// an LFO, an envelope and the voicing. A field a classic setting row names is keyed and ruled by that row; the rest
/// take structural keys. Shared records (a pitch, a range) take their rules from the first oscillator's rows, which
/// every owner of the record shares.

#include "instruments/classic/setting_rows.h"
#include "plugin/setting_fields.h"
#include "plugin/sync_codec.h"
#include "plugin/types/interpolation_mode.h"
#include "plugin/types/setting.h"
#include "plugin/types/sync.h"
#include "serialization/schema/containers.h"
#include "serialization/schema/descriptor.h"
#include "serialization/schema/fields.h"
#include "serialization/schema/hex_bytes.h"
#include "serialization/schema/raw_word.h"
#include "serialization/schema/reader.h"
#include "serialization/schema/report.h"
#include "serialization/schema/typed_ops.h"
#include "serialization/schema/walk_context.h"
#include "serialization/schema/writer.h"
#include "synth/engines/engine_state.h"
#include "synth/engines/engine_table.h"
#include "synth/modulation/envelope_state.h"
#include "synth/modulation/lfo_state.h"
#include "synth/sources/source_state.h"
#include "synth/voice/voicing_state.h"
import deluge.base.numeric.fixed_point;

import std.compat;
import deluge.instruments.classic.types;

namespace deluge::instruments::classic::schema::detail {

namespace sch = serialization::schema;
using plugin::binds_each_row;
using plugin::key_of;
using plugin::rows_are_bound;
using plugin::setting;
using plugin::setting_at;
using plugin::setting_with;
using setting_rows::kRows;

[[nodiscard]] consteval const plugin::SettingInfo& row(std::string_view path) {
	return *plugin::find_setting(kRows, path);
}

/// A sample's interpolation as its row stores it: `linearInterpolation`, true for linear.
inline void write_linear(const plugin::InterpolationMode& mode, const sch::ScalarRule& /*rule*/, sch::Writer& out) {
	out.boolean(mode == plugin::InterpolationMode::Linear);
}
inline std::expected<void, sch::LoadError::Kind> read_linear(plugin::InterpolationMode& mode,
                                                             const sch::ScalarRule& /*rule*/, sch::Reader& in,
                                                             sch::WalkContext& /*walk*/) {
	const std::optional<bool> linear = in.boolean();
	if (!linear) {
		return std::unexpected(sch::LoadError::Kind::WrongType);
	}
	mode = *linear ? plugin::InterpolationMode::Linear : plugin::InterpolationMode::Smooth;
	return {};
}
inline constexpr sch::ScalarCodec kLinearInterpolation = sch::scalar_codec_of<&write_linear, &read_linear>("bool");

inline constexpr sch::ScalarCodec kSyncType = plugin::kSyncTypeCodec<plugin::SyncType>;

// A virtual-analog shape and an input channel are written as the oscillator type words that name them.
static_assert(std::to_underlying(synth::VaShape::Supersaw) == std::to_underlying(types::OscType::Supersaw));
inline constexpr std::span<const std::string_view> kVaShapeWords =
    std::span<const std::string_view>{setting_rows::kOscTypes}.first(std::to_underlying(synth::VaShape::Supersaw) + 1);
static_assert(std::to_underlying(types::OscType::InputR) == std::to_underlying(types::OscType::InputL) + 1
              && std::to_underlying(types::OscType::InputStereo) == std::to_underlying(types::OscType::InputL) + 2);
inline constexpr std::span<const std::string_view> kInputChannelWords =
    std::span<const std::string_view>{setting_rows::kOscTypes}.subspan(std::to_underlying(types::OscType::InputL), 3);

// A pitch: its tuning, and the phase a note retriggers at (none: it runs free) as its raw word. The phase row's
// range is the menu's signed view of that word, so the field keeps the word's own.
inline constexpr sch::FieldDesc kPhase =
    sch::value_with<base::numeric::UQ<32>>(sch::kRawWord<base::numeric::UQ<32>>, {});
inline constexpr std::array kPitchFields{
    setting_at<synth::Pitch, [](auto& pitch) -> auto& { return pitch.tuning.transpose; }>(row("osc1/transpose")),
    setting_at<synth::Pitch, [](auto& pitch) -> auto& { return pitch.tuning.cents; }>(row("osc1/cents")),
    sch::optional<&synth::Pitch::retrigger>(key_of(row("osc1/retrigPhase")), kPhase),
};
inline constexpr sch::RecordDesc kPitchDesc = sch::closed_record<kPitchFields>("pitch");
inline constexpr sch::FieldDesc kPitchValue = sch::value_record(kPitchDesc);
static_assert(binds_each_row(kPitchFields, kRows, "dx7"), "every DX7 row is a pitch field");
static_assert(binds_each_row(kPitchFields, kRows, "modulator1"), "every modulator row is a pitch field");

/// A zone's sample position as a signed number: the model's unsigned 64-bit position written as its two's-complement
/// value, so a legacy file's -1 (read sign-extended, the widest position) is written back as -1, as the element codec
/// writes it, and any position up to 2^63 as itself.
inline void write_sample_pos(const uint64_t& pos, const sch::ScalarRule& /*rule*/, sch::Writer& out) {
	out.integer(static_cast<int64_t>(pos));
}
inline std::expected<void, sch::LoadError::Kind> read_sample_pos(uint64_t& pos, const sch::ScalarRule& /*rule*/,
                                                                 sch::Reader& in, sch::WalkContext& /*walk*/) {
	const std::optional<int64_t> number = in.integer();
	if (!number) {
		return std::unexpected(sch::LoadError::Kind::WrongType);
	}
	pos = static_cast<uint64_t>(*number);
	return {};
}
inline constexpr sch::ScalarCodec kSamplePos = sch::scalar_codec_of<&write_sample_pos, &read_sample_pos>("integer");

inline constexpr std::array kZoneFields{
    sch::scalar_with<&synth::SampleZone::start>("start", kSamplePos, {}),
    sch::scalar_with<&synth::SampleZone::end>("end", kSamplePos, {}),
    sch::scalar<&synth::SampleZone::loop_start>("loopStart"),
    sch::scalar<&synth::SampleZone::loop_end>("loopEnd"),
};
inline constexpr sch::RecordDesc kZoneDesc = sch::closed_record<kZoneFields>("zone");

inline constexpr std::array kRangeFields{
    sch::scalar<&synth::SourceRange::top_note>("topNote"),
    sch::scalar<&synth::SourceRange::file_path>(key_of(row("osc1/fileName"))),
    sch::record<&synth::SourceRange::zone>(key_of(row("osc1/zone")), kZoneDesc),
    setting_at<synth::SourceRange, [](auto& range) -> auto& { return range.tuning.transpose; }>(row("osc1/transpose")),
    setting_at<synth::SourceRange, [](auto& range) -> auto& { return range.tuning.cents; }>(row("osc1/cents")),
};
inline constexpr sch::RecordDesc kRangeDesc = sch::closed_record<kRangeFields>("range");
inline constexpr sch::FieldDesc kRangeValue = sch::value_record(kRangeDesc);

inline constexpr std::array kPlaybackFields{
    setting<&synth::SamplePlayback::repeat_mode>(row("osc1/loopMode")),
    setting<&synth::SamplePlayback::time_stretch_amount>(row("osc1/timeStretchAmount")),
    setting_with<&synth::SamplePlayback::interpolation>(row("osc1/linearInterpolation"), kLinearInterpolation),
    setting<&synth::SamplePlayback::pitch_and_speed_independent>(row("osc1/timeStretchEnable")),
    setting<&synth::SamplePlayback::reversed>(row("osc1/reversed")),
};
inline constexpr sch::RecordDesc kPlaybackDesc = sch::closed_record<kPlaybackFields>("playback");

inline constexpr std::array kVaFields{
    sch::record<&synth::VaState::pitch>("pitch", kPitchDesc),
    sch::scalar<&synth::VaState::shape>("shape", {.words = kVaShapeWords}),
};
inline constexpr sch::RecordDesc kVaDesc = sch::closed_record<kVaFields>("va");

inline constexpr std::array kWavetableFields{
    sch::record<&synth::WavetableState::pitch>("pitch", kPitchDesc),
    sch::list<&synth::WavetableState::ranges>("ranges", kRangeValue),
};
inline constexpr sch::RecordDesc kWavetableDesc = sch::closed_record<kWavetableFields>("wavetable");

inline constexpr std::array kSampleFields{
    sch::record<&synth::SampleState::playback>("playback", kPlaybackDesc),
    sch::list<&synth::SampleState::ranges>("ranges", kRangeValue),
};
inline constexpr sch::RecordDesc kSampleDesc = sch::closed_record<kSampleFields>("sample");

inline constexpr std::array kInputFields{
    sch::record<&synth::InputState::pitch>("pitch", kPitchDesc),
    sch::scalar<&synth::InputState::channel>("channel", {.words = kInputChannelWords}),
};
inline constexpr sch::RecordDesc kInputDesc = sch::closed_record<kInputFields>("input");

/// A slot's kinds, in SlotState's order.
inline constexpr std::array kSlotAlternatives{sch::Alternative{.word = "va", .record = &kVaDesc},
                                              sch::Alternative{.word = "wavetable", .record = &kWavetableDesc},
                                              sch::Alternative{.word = "sample", .record = &kSampleDesc},
                                              sch::Alternative{.word = "input", .record = &kInputDesc}};
inline constexpr sch::VariantDesc kSlotKinds = sch::variant_of<synth::SlotState>(kSlotAlternatives);
inline constexpr sch::FieldDesc kSlotValue = sch::value_variant(kSlotKinds);

inline constexpr std::array kDualFields{
    sch::list<&synth::DualSourceState::slots>("slots", kSlotValue),
    setting<&synth::DualSourceState::sync>(row("osc2/oscillatorSync")),
};
inline constexpr sch::RecordDesc kDualDesc = sch::closed_record<kDualFields>("dual");

// An oscillator's type is the slot's kind, with the virtual-analog shape or the input channel; its sample and
// wavetable ranges are the sample's and the wavetable's `ranges`.
inline constexpr std::array<std::string_view, 3> kOsc1Derived{"osc1/type", "osc1/sampleRanges", "osc1/wavetableRanges"};
inline constexpr std::array<std::string_view, 3> kOsc2Derived{"osc2/type", "osc2/sampleRanges", "osc2/wavetableRanges"};
static_assert(rows_are_bound({kPitchFields, kPlaybackFields, kRangeFields, kDualFields}, kRows, "osc1", kOsc1Derived),
              "every first oscillator row is a field");
static_assert(rows_are_bound({kPitchFields, kPlaybackFields, kRangeFields, kDualFields}, kRows, "osc2", kOsc2Derived),
              "every second oscillator row is a field");

inline constexpr std::array kSubtractiveFields{
    sch::record<&synth::SubtractiveState::oscillators>("oscillators", kDualDesc)};
inline constexpr sch::RecordDesc kSubtractiveDesc = sch::closed_record<kSubtractiveFields>("subtractive");
inline constexpr std::array kRingModFields{sch::record<&synth::RingModState::oscillators>("oscillators", kDualDesc)};
inline constexpr sch::RecordDesc kRingModDesc = sch::closed_record<kRingModFields>("ringmod");

inline constexpr std::array kFmFields{
    sch::list<&synth::FmState::carriers>("carriers", kPitchValue),
    sch::list<&synth::FmState::modulators>("modulators", kPitchValue),
    setting<&synth::FmState::sync>(row("osc2/oscillatorSync")),
    setting<&synth::FmState::modulator1_to_modulator0>(row("modulator2/toModulator1")),
};
inline constexpr sch::RecordDesc kFmDesc = sch::closed_record<kFmFields>("fm");
static_assert(rows_are_bound({kPitchFields, kFmFields}, kRows, "modulator2"), "every modulator row is a field");

inline constexpr std::size_t kDxParams = std::tuple_size_v<decltype(synth::DxPatch::params)>;
inline constexpr std::array kDxPatchFields{
    sch::scalar_with<&synth::DxPatch::params>("params", sch::kHexBytes<std::array<uint8_t, kDxParams>>,
	                                          sch::kHexBytesRule<kDxParams>),
    sch::scalar<&synth::DxPatch::engine_mode>("engineMode"),
    sch::scalar<&synth::DxPatch::random_detune>("randomDetune"),
};
inline constexpr sch::RecordDesc kDxPatchDesc = sch::closed_record<kDxPatchFields>("dxPatch");

inline constexpr sch::FieldDesc kDxPatchValue = sch::value_record(kDxPatchDesc);
inline constexpr std::array kDx7Fields{
    sch::record<&synth::Dx7State::pitch>("pitch", kPitchDesc),
    sch::optional<&synth::Dx7State::patch>("patch", kDxPatchValue),
};
inline constexpr sch::RecordDesc kDx7Desc = sch::closed_record<kDx7Fields>("dx7");

/// The record of engine @p Row's state.
template <class Row>
[[nodiscard]] consteval const sch::RecordDesc* engine_record() {
	if constexpr (std::same_as<typename Row::State, synth::SubtractiveState>) {
		return &kSubtractiveDesc;
	}
	else if constexpr (std::same_as<typename Row::State, synth::RingModState>) {
		return &kRingModDesc;
	}
	else if constexpr (std::same_as<typename Row::State, synth::FmState>) {
		return &kFmDesc;
	}
	else {
		static_assert(std::same_as<typename Row::State, synth::Dx7State>, "an engine row with no record");
		return &kDx7Desc;
	}
}

/// The engines' kinds, in EngineState's order, each written as the word the mode row names its mode by.
template <class... Rows>
[[nodiscard]] consteval std::array<sch::Alternative, sizeof...(Rows)>
engine_alternatives(std::tuple<Rows...>* /*rows*/) {
	return {sch::Alternative{.word = row("mode").choices[std::to_underlying(Rows::kMode)],
	                         .record = engine_record<Rows>()}...};
}
inline constexpr auto kEngineAlternatives = engine_alternatives(static_cast<synth::EngineRows*>(nullptr));
inline constexpr sch::VariantDesc kEngineKinds = sch::variant_of<synth::EngineState>(kEngineAlternatives);

inline constexpr std::array kLfoFields{
    setting<&synth::LfoState::shape>(row("lfo1/type")),
    setting_with<&synth::LfoState::sync_type>(row("lfo1/syncType"), kSyncType),
    setting_with<&synth::LfoState::sync_level>(row("lfo1/syncLevel"), plugin::kSyncLevelCodec),
};
inline constexpr sch::RecordDesc kLfoDesc = sch::closed_record<kLfoFields>("lfo");
static_assert(binds_each_row(kLfoFields, kRows, "lfo1") && binds_each_row(kLfoFields, kRows, "lfo2")
                  && binds_each_row(kLfoFields, kRows, "lfo3") && binds_each_row(kLfoFields, kRows, "lfo4"),
              "every LFO row is a field");

inline constexpr std::array kEnvelopeFields{
    setting<&synth::EnvelopeState::mode>(row("envelope1Settings/mode")),
    setting<&synth::EnvelopeState::curve>(row("envelope1Settings/curve")),
    setting<&synth::EnvelopeState::follow>(row("envelope1Settings/follow")),
};
inline constexpr sch::RecordDesc kEnvelopeDesc = sch::closed_record<kEnvelopeFields>("envelope");
static_assert(binds_each_row(kEnvelopeFields, kRows, "envelope1Settings")
                  && binds_each_row(kEnvelopeFields, kRows, "envelope2Settings")
                  && binds_each_row(kEnvelopeFields, kRows, "envelope3Settings")
                  && binds_each_row(kEnvelopeFields, kRows, "envelope4Settings"),
              "every envelope row is a field");

inline constexpr std::array kUnisonFields{
    setting<&synth::UnisonState::count>(row("unison/num")),
    setting<&synth::UnisonState::detune>(row("unison/detune")),
    setting<&synth::UnisonState::spread>(row("unison/spread")),
};
inline constexpr sch::RecordDesc kUnisonDesc = sch::closed_record<kUnisonFields>("unison");
static_assert(binds_each_row(kUnisonFields, kRows, "unison"), "every unison row is a field");

inline constexpr std::array kVoicingFields{
    setting<&synth::VoicingState::polyphony>(row("polyphonic")),
    setting<&synth::VoicingState::max_voices>(row("maxVoices")),
    setting<&synth::VoicingState::priority>(row("voicePriority")),
    setting_at<synth::VoicingState, [](auto& voicing) -> auto& { return voicing.master.transpose; }>(row("transpose")),
    setting_at<synth::VoicingState, [](auto& voicing) -> auto& { return voicing.master.cents; }>(row("cents")),
    sch::record<&synth::VoicingState::unison>("unison", kUnisonDesc),
};
inline constexpr sch::RecordDesc kVoicingDesc = sch::closed_record<kVoicingFields>("voicing");
// The mode row is the engine's kind.
inline constexpr std::array<std::string_view, 1> kVoicingDerived{"mode"};
static_assert(binds_each_row(kVoicingFields, kRows, "", kVoicingDerived), "every row with no prefix is a field");

} // namespace deluge::instruments::classic::schema::detail
