#pragma once

/// @file
/// @brief Setting groups: a song setting's record, named by an address and a path, with the table a menu reads.
///
/// A group is one family of settings that live together on one owner's record: the song's own settings, a track's
/// identity, its instrument device's fields, a lane's identity, a note row's, an audio clip's descriptor. Each has a
/// table of `plugin::SettingInfo` rows (the same form an engine's settings take), and the record read and write here.
/// Values are in their file form: the text `check_setting` checks. Writing checks the value against the row and
/// changes nothing when the owner, the path or the value is refused; the engine side follows through the bridge's
/// projection (`model/project_bridge/setting_projection.h`). The DEVICE group is the one table no song holds: its rows
/// (`project/device_settings.h`) are the device's own settings, which the host keeps, so reading or writing
/// one here finds no owner.

#include "plugin/types/setting.h"
#include "project/arp_record.h"
#include "project/clip_address.h"
#include "project/instrument_slot.h"
#include "project/kit_row_address.h"
#include "project/note_address.h"

import std.compat;
import deluge.serialization.value;

namespace deluge::project {

class Recorder;
class Song;

/// @brief Which family of settings an address names.
///
/// Each says which plugin::SettingContext a host passes when it asks whether a row's menu shows, under the host
/// contract in plugin::SettingContext: the Owner (the menu's scope) and the Instrument (what plays the notes, the
/// track's or a kit lane's drum).
enum class SettingGroupId : uint8_t {
	SONG,              ///< the song's own: reverb and its model, swing interval, disabled scales. SONG, NONE
	TRACK,             ///< a track's identity: its name. TRACK, the track's
	INSTRUMENT_DEVICE, ///< a track's MIDI or CV instrument: channel, device definition, Y-axis, collapse, CV2. TRACK,
	                   ///< MIDI or CV
	LANE,              ///< a kit lane's identity: its name. KIT_LANE, the lane's drum
	NOTE_ROW,          ///< a note row's own: its direction. KIT_LANE and the lane's drum for a kit row, else CLIP and
	                   ///< the track's
	AUDIO_CLIP,        ///< an audio clip's descriptor: markers, tuning, playback. CLIP, AUDIO
	CLIP,              ///< a clip's identity and playback: its name and direction. CLIP, the track's
	CLIP_VALUES,       ///< the values a clip holds over its track's: MIDI program, bend ranges. CLIP, the track's
	AUDIO_INPUT,       ///< an audio track's input: its mode, channel and the track it records from. TRACK, AUDIO
	CLIP_ARP,          ///< a clip's arp, in its value layer: a synth's, a MIDI or CV clip's, or the whole kit's. CLIP,
	                   ///< the track's (KIT for the whole kit's)
	LANE_ARP,          ///< a kit row's arp, its lane's note device. KIT_LANE, the lane's drum
	SOUND_ROUTING,     ///< a synth track's or a sound kit row's routing beyond its instrument: the sidechain send and
	                   ///< the MIDI output. TRACK and the track's synth, or KIT_LANE and the lane's drum
	DEVICE,            ///< Owner DEVICE, Instrument NONE: the device's own settings, which no song holds
};

/// @brief How many setting groups there are. Code that numbers owners after the groups (the host's name table)
/// derives its indices from it.
///
/// To add a group: append it to SettingGroupId, give it a case in `is_counted_by_group_count`, and raise this by one.
/// Both a missing case and a missing bump fail to compile.
inline constexpr uint8_t kSettingGroupCount = 13;

/// @brief Whether kSettingGroupCount counts @p group, for the static_assert below. The switch names every group, so a
/// new one fails to compile (-Werror=switch) until it has a case here; a named group is counted when its value is below
/// kSettingGroupCount, so a new group without the bump is not. A value no group has is counted.
/// @param group The group to check, or any uint8 value cast to the enum.
/// @return True when @p group's value is below kSettingGroupCount, or when it names no group.
[[nodiscard]] constexpr bool is_counted_by_group_count(SettingGroupId group) {
	switch (group) {
	case SettingGroupId::SONG:
	case SettingGroupId::TRACK:
	case SettingGroupId::INSTRUMENT_DEVICE:
	case SettingGroupId::LANE:
	case SettingGroupId::NOTE_ROW:
	case SettingGroupId::AUDIO_CLIP:
	case SettingGroupId::CLIP:
	case SettingGroupId::CLIP_VALUES:
	case SettingGroupId::AUDIO_INPUT:
	case SettingGroupId::CLIP_ARP:
	case SettingGroupId::LANE_ARP:
	case SettingGroupId::SOUND_ROUTING:
	case SettingGroupId::DEVICE:
		return static_cast<uint8_t>(group) < kSettingGroupCount;
	}
	return true;
}

/// @brief Whether every uint8 value is counted (is_counted_by_group_count), the groups included.
/// @return True when kSettingGroupCount counts every SettingGroupId.
[[nodiscard]] constexpr bool every_group_is_counted() {
	for (int32_t value = 0; value <= std::numeric_limits<uint8_t>::max(); ++value) {
		if (!is_counted_by_group_count(static_cast<SettingGroupId>(value))) {
			return false;
		}
	}
	return true;
}
static_assert(every_group_is_counted(), "kSettingGroupCount counts every SettingGroupId: raise it with a new group");

/// @brief The song itself, as an owner.
struct SongAddress {
	auto operator<=>(const SongAddress&) const = default;
};

/// @brief A track, by its output's durable id.
struct TrackAddress {
	uint32_t output_id{0};
	auto operator<=>(const TrackAddress&) const = default;
};

/// @brief A kit lane, by its kit's and drum's durable ids.
using LaneAddress = KitRowAddress;

/// @brief The device itself, as an owner: the settings it keeps whatever song is loaded, which no song's record holds.
struct DeviceAddress {
	auto operator<=>(const DeviceAddress&) const = default;
};

/// @brief Whose record a setting is on.
using SettingOwner = std::variant<SongAddress, TrackAddress, LaneAddress, ClipAddress, NoteRowAddress, DeviceAddress>;

/// @brief Whose gold knobs a mode belongs to: the song's own, or a track's (a kit row's knobs are its kit's).
using KnobModeOwner = std::variant<SongAddress, TrackAddress>;

/// @brief One group on one owner.
struct SettingAddress {
	SettingGroupId group{SettingGroupId::SONG};
	SettingOwner owner{SongAddress{}};
	bool operator==(const SettingAddress&) const = default;
};

/// @brief The rows of @p group.
/// @param group The group.
/// @return Its table; every path a read or write of the group takes.
[[nodiscard]] std::span<const plugin::SettingInfo> table_of(SettingGroupId group);

/// @brief @p address's value at @p path, in its file form.
/// @param song    The song whose records hold it.
/// @param address The group and owner.
/// @param path    A path of the group's table.
/// @return The value, or nullopt when the owner does not resolve or the group has no such path; always nullopt for
///         the DEVICE group, which no song holds.
[[nodiscard]] std::optional<serialization::Value> read_setting(Song& song, const SettingAddress& address,
                                                               std::string_view path);
/// @copydoc read_setting
[[nodiscard]] std::optional<serialization::Value> read_setting(const Song& song, const SettingAddress& address,
                                                               std::string_view path);

/// @brief @p record's value at arp path @p path, in its file form: what the CLIP_ARP and LANE_ARP groups read.
/// @param record The arp's record.
/// @param path   A path of the arp groups' table.
/// @return The value; a host value the record does not hold reads as its row's default. Nullopt for any other path.
[[nodiscard]] std::optional<serialization::Value> arp_setting_value(const ArpRecord& record, std::string_view path);

/// @brief A record as it was before a write, for a group whose record a write's own path cannot put back: an arp's,
///        whose preset writes three fields and whose first write creates it; a sound's routing, whose unset note no
///        row value writes. Empty for every other group, whose writes touch their path alone.
struct SettingRecordSnapshot {
	std::optional<std::optional<ArpRecord>> arp; ///< the arp record slot, when the address names one
	std::optional<SoundRouting> routing;         ///< the routing, when the address names one
};

/// @brief @p address's record as it is now, for restore_setting_record.
/// @param song    The song whose records hold it.
/// @param address The group and owner.
/// @param by      What notes the records it reaches to write.
/// @return The snapshot; empty for a group whose writes touch their path alone, or an owner that does not resolve.
[[nodiscard]] SettingRecordSnapshot snapshot_setting_record(Song& song, const SettingAddress& address, Recorder by);

/// @brief Put @p address's record back as @p snapshot took it.
/// @param song     The song whose records hold it.
/// @param address  The group and owner the snapshot was taken at.
/// @param snapshot What snapshot_setting_record returned.
/// @param by       What notes the record's write.
/// @return True when the snapshot held a record and it was put back; false for an empty snapshot.
bool restore_setting_record(Song& song, const SettingAddress& address, const SettingRecordSnapshot& snapshot,
                            Recorder by);

/// @brief Whether @p group's value at @p path is a command its record derives rather than holds: an arp's preset, which
///        writes the modes it stands for and reads back as the preset those modes make (so "custom" reads as "up").
/// @param group The group.
/// @param path  A path of the group's table.
/// @return True for a derived command row.
[[nodiscard]] bool is_derived_setting(SettingGroupId group, std::string_view path);

/// @brief Whether @p address holds its own value at @p path. Every setting does but a clip value (and a kit row's bend
///        range) a clip leaves to its track, and an arp's host value where it is a param.
/// @param song    The song whose records hold it.
/// @param address The group and owner.
/// @param path    A path of the group's table.
/// @return False for an unheld clip value, or an owner that does not resolve; true otherwise.
[[nodiscard]] bool holds_setting(Song& song, const SettingAddress& address, std::string_view path);
/// @copydoc holds_setting
[[nodiscard]] bool holds_setting(const Song& song, const SettingAddress& address, std::string_view path);

/// @brief Forget @p address's own value at @p path, so it plays its track's again. Only a clip value (and a kit row's
///        bend range, and an arp's host value) can be forgotten; any other setting is left as it is.
/// @param song    The song whose records hold it.
/// @param address The group and owner.
/// @param path    A path of the group's table.
/// @param by      What notes the record's write.
void forget_setting(Song& song, const SettingAddress& address, std::string_view path, Recorder by);

/// @brief Set @p address's value at @p path in its record.
/// @param song    The song whose records hold it.
/// @param address The group and owner.
/// @param path    A path of the group's table.
/// @param value   The new value, in its file form.
/// @param by      What notes the record's write.
/// @return True when written; false, with nothing changed, when the owner does not resolve, the group has no such
///         path, or the row refuses the value; always false for the DEVICE group, which no song holds.
[[nodiscard]] bool write_setting(Song& song, const SettingAddress& address, std::string_view path,
                                 const serialization::Value& value, Recorder by);

/// @brief The routing record @p owner names: a synth track's (a TrackAddress) or a sound kit row's (a LaneAddress).
/// @param song  The song whose records hold it.
/// @param owner The track or lane.
/// @return The record, or nullptr when the owner does not resolve or plays no instrument.
[[nodiscard]] const SoundRouting* sound_routing(const Song& song, const SettingOwner& owner);
/// @brief The routing record @p owner names, to write: noted first by @p by.
[[nodiscard]] SoundRouting* sound_routing(Song& song, const SettingOwner& owner, Recorder by);

/// @brief @p routing's value at @p path, a SOUND_ROUTING row, in its file form: an unset note reads 255, outside the
/// row, which its menu shows as its default.
/// @param routing The routing.
/// @param path    A path of the group's table.
/// @return The value, or nullopt for a path the group has no row for.
[[nodiscard]] std::optional<serialization::Value> read_routing_setting(const SoundRouting& routing,
                                                                       std::string_view path);

/// @brief Set @p routing's value at @p path, a SOUND_ROUTING row, checked against the row: a routing no record holds
/// (a sound outside the song) takes a write as its owner's record would.
/// @param routing The routing.
/// @param path    A path of the group's table.
/// @param value   The new value, in its file form.
/// @return True when written; false, with nothing changed, when the row refuses the path or the value.
[[nodiscard]] bool write_routing_setting(SoundRouting& routing, std::string_view path,
                                         const serialization::Value& value);

} // namespace deluge::project
