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
/// @brief The schemas of the MIDI settings documents: a device's settings, a mappings file, MIDI follow's settings.

#include "project/device_settings.h"
#include "project/midi_settings.h"
#include "project/schema/mapping_schema.h"
#include "project/schema/param_target_schema.h"
#include "serialization/schema/containers.h"
#include "serialization/schema/descriptor.h"
#include "serialization/schema/fields.h"
#include "serialization/schema/reader.h"
#include "serialization/schema/report.h"
#include "serialization/schema/walk_context.h"
#include "serialization/schema/writer.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

namespace deluge::project::schema {

namespace sch = deluge::serialization::schema;
namespace midi_settings_detail {

/// The words of the channels past 0 to 15, from kLowerZoneChannel up.
inline constexpr std::array<std::string_view, 3> kChannelWords{"lowerZone", "upperZone", "follow"};
static_assert(kChannelWords.size() == kFollowChannel - kLowerZoneChannel + 1);

/// Writes a channel 0 to 15 as 1 to 16, and one past them as its word.
inline void write_channel(const void* member, const sch::ScalarRule& /*rule*/, sch::Writer& out) {
	const uint8_t channel = *static_cast<const uint8_t*>(member);
	if (channel < kLowerZoneChannel) {
		out.integer(channel + 1);
		return;
	}
	out.text(kChannelWords[std::min<std::size_t>(channel - kLowerZoneChannel, kChannelWords.size() - 1)]);
}

/// Reads 1 to 16 (clamped, with a note) or a word up to the rule's max (else noted and left as it was).
inline std::expected<void, sch::LoadError::Kind> read_channel(void* member, const sch::ScalarRule& rule,
                                                              sch::Reader& in, sch::WalkContext& context) {
	auto& channel = *static_cast<uint8_t*>(member);
	if (in.peek() == sch::Token::TEXT) {
		const std::optional<std::string> word = in.text();
		const auto* const named = std::ranges::find(kChannelWords, word.value_or(std::string{}));
		const int64_t value = int64_t{kLowerZoneChannel} + (named - kChannelWords.begin());
		if (named == kChannelWords.end() || value > rule.max) {
			context.note(sch::LoadNote::Kind::UnknownWord);
			return {};
		}
		channel = static_cast<uint8_t>(value);
		return {};
	}
	const std::optional<int64_t> number = in.integer();
	if (!number) {
		return std::unexpected(sch::LoadError::Kind::WRONG_TYPE);
	}
	const int64_t held = std::clamp<int64_t>(*number, 1, 16);
	if (held != *number) {
		context.note(sch::LoadNote::Kind::Clamped);
	}
	channel = static_cast<uint8_t>(held - 1);
	return {};
}

/// A channel: 1 to 16, or a word.
inline constexpr sch::ScalarCodec kChannelCodec{.form = "channel", .write = &write_channel, .read = &read_channel};

inline constexpr std::array<std::string_view, 3> kControlTypeWords{"note", "cc", "programChange"};
static_assert(kControlTypeWords.size() == std::to_underlying(MidiControlType::ProgramChange) + 1);
inline constexpr std::array<std::string_view, 2> kParamScopeWords{"sound", "global"};
static_assert(kParamScopeWords.size() == std::to_underlying(ParamScope::Global) + 1);
/// The global commands' words, in GlobalCommand order.
inline constexpr std::array<std::string_view, kGlobalCommandCount> kCommandWords{
    "restart", "play", "record", "tap",       "loop",     "loopLayering",
    "undo",    "redo", "fill",   "transpose", "nextSong", "shift"};
inline constexpr std::array<std::string_view, 8> kFeedbackChannelWords{"none",  "a",         "b",         "c",
                                                                       "track", "trackAndA", "trackAndB", "trackAndC"};
static_assert(kFeedbackChannelWords.size() == std::to_underlying(FollowFeedbackChannel::TrackAndC) + 1);
inline constexpr std::array<std::string_view, 4> kFeedbackAutomationWords{"disabled", "low", "medium", "high"};
static_assert(kFeedbackAutomationWords.size() == std::to_underlying(FollowFeedbackAutomation::High) + 1);

inline constexpr sch::FieldDesc kName = sch::value_scalar<std::string>();

// A device's settings

inline constexpr std::array kConnectionFields{
    sch::scalar<&MidiConnection::send_clock>("sendClock"),
    sch::scalar<&MidiConnection::receive_clock>("receiveClock"),
    sch::scalar<&MidiConnection::thru>("thru"),
    sch::scalar<&MidiConnection::relative>("relative"),
    sch::scalar<&MidiConnection::velocity_to_level>("velocityToLevel"),
};
inline constexpr sch::RecordDesc kConnectionDesc =
    sch::open_record<&MidiConnection::extras>("midiConnection", kConnectionFields);

inline constexpr std::array kZoneCountsFields{
    sch::scalar<&MidiZoneCounts::lower_members>("lowerMembers", {.min = 0, .max = 15, .words = {}}),
    sch::scalar<&MidiZoneCounts::upper_members>("upperMembers", {.min = 0, .max = 15, .words = {}}),
};
inline constexpr sch::RecordDesc kZoneCountsDesc =
    sch::open_record<&MidiZoneCounts::extras>("midiZoneCounts", kZoneCountsFields);
inline constexpr std::array kZonesFields{
    sch::record<&MidiZones::in>("in", kZoneCountsDesc),
    sch::record<&MidiZones::out>("out", kZoneCountsDesc),
};
inline constexpr sch::RecordDesc kZonesDesc = sch::open_record<&MidiZones::extras>("midiZones", kZonesFields);

inline constexpr std::array kDeviceSettingsFields{
    sch::variant<&MidiDeviceSettings::device>("device", kMidiDeviceKinds),
    sch::record<&MidiDeviceSettings::connection>("connection", kConnectionDesc),
    sch::record<&MidiDeviceSettings::zones>("zones", kZonesDesc),
    sch::list<&MidiDeviceSettings::mappings>("mappings", kName),
};
static_assert(sch::keys_unique(kDeviceSettingsFields));

// A mappings file

inline constexpr sch::FieldDesc kNoteOrCc = sch::value_scalar<uint8_t>({.min = 0, .max = 127, .words = {}});
inline constexpr std::array kControlFields{
    sch::scalar<&MidiControl::type>("type", {.words = kControlTypeWords}),
    sch::scalar_with<&MidiControl::channel>("channel", kChannelCodec, {.min = 0, .max = kFollowChannel, .words = {}}),
    sch::optional<&MidiControl::number>("number", kNoteOrCc),
};
inline constexpr sch::RecordDesc kControlDesc = sch::open_record<&MidiControl::extras>("midiControl", kControlFields);
inline constexpr sch::FieldDesc kControlValue = sch::value_record(kControlDesc);

inline constexpr std::array kParamBindingFields{
    sch::record<&ParamBindingTarget::param>("param", kParamTargetDesc),
    sch::scalar<&ParamBindingTarget::scope>("scope", {.words = kParamScopeWords}),
};
inline constexpr sch::RecordDesc kParamBindingDesc = sch::closed_record("midiParamBinding", kParamBindingFields);
inline constexpr std::array kCommandBindingFields{
    sch::scalar<&CommandBindingTarget::command>("command", {.words = kCommandWords}),
};
inline constexpr sch::RecordDesc kCommandBindingDesc = sch::closed_record("midiCommandBinding", kCommandBindingFields);

/// One per alternative of BindingTarget, in its order.
inline constexpr std::array kBindingTargetAlternatives{
    sch::Alternative{.word = "param", .record = &kParamBindingDesc},
    sch::Alternative{.word = "command", .record = &kCommandBindingDesc},
};
static_assert(kBindingTargetAlternatives.size() == std::variant_size_v<BindingTarget>);
inline constexpr sch::VariantDesc kBindingTargetKinds = sch::variant_of<BindingTarget>(kBindingTargetAlternatives);

inline constexpr std::array kBindingFields{
    sch::optional<&MidiBinding::control>("control", kControlValue),
    sch::variant<&MidiBinding::target>("target", kBindingTargetKinds),
};
inline constexpr sch::RecordDesc kBindingDesc = sch::open_record<&MidiBinding::extras>("midiBinding", kBindingFields);
inline constexpr sch::FieldDesc kBindingValue = sch::value_record(kBindingDesc);

inline constexpr std::array kMappingsFields{
    sch::skipping_unknown_kinds(sch::list<&MidiMappings::bindings>("bindings", kBindingValue)),
};

// MIDI follow's settings

inline constexpr std::array kFollowChannelFields{
    sch::scalar_with<&FollowChannel::channel_or_zone>("channel", kChannelCodec,
                                                      {.min = 0, .max = kUpperZoneChannel, .words = {}}),
    sch::optional<&FollowChannel::device>("device", mapping_detail::kDevice),
};
inline constexpr sch::RecordDesc kFollowChannelDesc =
    sch::open_record<&FollowChannel::extras>("midiFollowChannel", kFollowChannelFields);
inline constexpr sch::FieldDesc kFollowChannelValue = sch::value_record(kFollowChannelDesc);

using FollowChannels = decltype(MidiFollowSettings::channels);

/// The follow channels' keys, in MIDIFollowChannelType order.
inline constexpr std::array<std::string_view, kNumFollowChannels> kFollowChannelKeys{
    "a",      "b",      "c",       "track1",  "track2",  "track3",  "track4",  "track5",  "track6", "track7",
    "track8", "track9", "track10", "track11", "track12", "track13", "track14", "track15", "track16"};

template <std::size_t... I>
[[nodiscard]] consteval auto follow_channels_fields(std::index_sequence<I...> /*channels*/) {
	return std::array{sch::skipping_unknown_kinds(
	    sch::optional_at<FollowChannels, FollowChannels, [](auto& channels) -> auto& { return channels[I]; }>(
	        kFollowChannelKeys[I], kFollowChannelValue))...};
}
inline constexpr auto kFollowChannelsFields = follow_channels_fields(std::make_index_sequence<kNumFollowChannels>{});
static_assert(sch::keys_unique(kFollowChannelsFields));
inline constexpr sch::RecordDesc kFollowChannelsDesc = sch::closed_record("midiFollowChannels", kFollowChannelsFields);

inline constexpr std::array kFeedbackFields{
    sch::scalar<&FollowFeedback::channel>("channel", {.words = kFeedbackChannelWords}),
    sch::scalar<&FollowFeedback::automation>("automation", {.words = kFeedbackAutomationWords}),
    sch::scalar<&FollowFeedback::filter>("filter"),
};
inline constexpr sch::RecordDesc kFeedbackDesc =
    sch::open_record<&FollowFeedback::extras>("midiFollowFeedback", kFeedbackFields);

inline constexpr std::array kFollowFields{
    sch::record<&MidiFollowSettings::channels>("channels", kFollowChannelsDesc),
    sch::scalar<&MidiFollowSettings::kit_root_note>("kitRootNote", {.min = 0, .max = 127, .words = {}}),
    sch::record<&MidiFollowSettings::feedback>("feedback", kFeedbackDesc),
    sch::scalar<&MidiFollowSettings::display_param_popup>("displayParamPopup"),
    sch::list<&MidiFollowSettings::mappings>("mappings", kName),
    sch::scalar<&MidiFollowSettings::flash_imported>("flashImported"),
    sch::scalar<&MidiFollowSettings::legacy_notice_shown>("legacyNoticeShown"),
};
static_assert(sch::keys_unique(kFollowFields));

} // namespace midi_settings_detail

/// @brief A device's settings (SETTINGS/MIDI/Devices/<label>.json): unknown keys kept.
inline constexpr sch::RecordDesc kMidiDeviceSettingsDesc =
    sch::open_record<&MidiDeviceSettings::extras>("midiDevice", midi_settings_detail::kDeviceSettingsFields);
/// @brief A mappings file (SETTINGS/MIDI/Mappings/<name>.json): unknown keys kept.
inline constexpr sch::RecordDesc kMidiMappingsDesc =
    sch::open_record<&MidiMappings::extras>("midiMappings", midi_settings_detail::kMappingsFields);
/// @brief MIDI follow's settings (SETTINGS/MIDI/Follow.json): unknown keys kept.
inline constexpr sch::RecordDesc kMidiFollowDesc =
    sch::open_record<&MidiFollowSettings::extras>("midiFollow", midi_settings_detail::kFollowFields);

inline constexpr sch::Schema<MidiDeviceSettings> kMidiDeviceSettingsSchema{&kMidiDeviceSettingsDesc};
inline constexpr sch::Schema<MidiMappings> kMidiMappingsSchema{&kMidiMappingsDesc};
inline constexpr sch::Schema<MidiFollowSettings> kMidiFollowSchema{&kMidiFollowDesc};

} // namespace deluge::project::schema
