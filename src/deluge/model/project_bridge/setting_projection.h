#pragma once

/// @file
/// @brief The engine side of a setting group: copying a group's record onto the engine object that plays it, and
///        reading that copy back.
///
/// A setting's record (`project/setting_group.h`) is its truth; the engine objects (the song's reverb and
/// clock, an `Output`, a `Drum`, a `NoteRow`, an `AudioClip`) hold a copy the render reads. `projectSetting` makes the
/// copy equal the record and runs what a change of that setting sets off. The `apply*Setting` functions are that copy
/// and its follow-ups for one owner: the projection calls them with the record's value, and a gesture on an owner
/// outside the current song (being loaded, previewed, built) calls them directly, there being no record to write.

#include "base/error.h"
#include "project/arp_record.h"
#include "project/clip_address.h"
#include "project/note_address.h"
#include "project/setting_group.h"

import std;
import deluge.serialization.value;

class ArpeggiatorSettings;
class AudioClip;
class AudioOutput;
class Clip;
class Drum;
class ExpressionParamSet;
class InstrumentClip;
class Kit;
class NoteRow;
class Output;
class Song;

namespace deluge::bridge {

/// @brief Copy @p address's value at @p path from its record onto the engine object, and run that setting's
///        follow-ups.
/// @param song    The song whose records and engine objects the address names.
/// @param address The group and owner.
/// @param path    A path of the group's table.
/// @param previous The record's value before the change, when there was one: what an engine that reads the record
///                 itself held before it (a note row's direction).
/// @param requested The value the change asked for. A derived command row (project::is_derived_setting) projects it,
///                  since its record reads back what the command made (an arp preset of "custom" reads as "up");
///                  every other row projects its record.
/// @return Error::UNSPECIFIED when the record or the engine owner does not resolve.
Error projectSetting(::Song& song, const project::SettingAddress& address, std::string_view path,
                     const serialization::Value* previous = nullptr, const serialization::Value* requested = nullptr);

/// @brief The engine copy's value at @p path, in the record's form: what the coherence check holds equal to the record.
/// @param song    The song whose engine objects the address names.
/// @param address The group and owner.
/// @param path    A path of the group's table.
/// @return The value, or nullopt when the engine owner does not resolve or the path has no engine copy.
std::optional<serialization::Value> engineSettingValue(::Song& song, const project::SettingAddress& address,
                                                       std::string_view path);

/// @name Applying one owner's setting to its engine object
/// @{
Error applySongSetting(::Song& song, std::string_view path, const serialization::Value& value);
Error applyTrackSetting(::Output& output, std::string_view path, const serialization::Value& value);
/// @brief Put @p output's recorded clipless bend ranges on the set it plays with no clip: a track loaded or left with
///        no clip plays what its file or its last edit gave it. A range never set leaves the set's own.
void projectCliplessBendRanges(::Output& output);
Error applyLaneSetting(::Drum& drum, std::string_view path, const serialization::Value& value);
/// A bound row reads its direction from the record, so a projection passes the direction the record held before
/// (@p previous): the row's setter works out the play position from the direction it is leaving.
Error applyNoteRowSetting(::NoteRow& row, ::InstrumentClip& clip, ::Song& song, std::string_view path,
                          const serialization::Value& value, const serialization::Value* previous = nullptr);
Error applyAudioClipSetting(::AudioClip& clip, ::Song& song, std::string_view path, const serialization::Value& value);
Error applyClipSetting(::Clip& clip, ::Song& song, std::string_view path, const serialization::Value& value);
Error applyAudioInputSetting(::AudioOutput& output, ::Song& song, std::string_view path,
                             const serialization::Value& value);
Error applyClipValueSetting(::InstrumentClip& clip, ::Song& song, std::string_view path,
                            const serialization::Value& value);
/// @}

/// @brief Whose arp an arp setting changes: a clip's (a synth's, a MIDI or CV clip's, or a kit's whole-kit arp), or a
///        kit row's.
struct ArpOwner {
	::InstrumentClip* clip{nullptr}; ///< the clip, for a clip's arp
	::Drum* drum{nullptr};           ///< the kit row, for a kit row's arp
	::Kit* kit{nullptr};             ///< the kit row's kit
};

/// @brief Whether @p owner's arp holds its host values (rate, gate, rhythm, …) as settings: a MIDI or CV clip's, a MIDI
///        or gate kit row's. Elsewhere they are params.
/// @param owner The arp's owner.
/// @return True where they are settings.
[[nodiscard]] bool arpHostValuesAreSettings(const ArpOwner& owner);

/// @brief Seed the arp record @p address names (a CLIP_ARP or LANE_ARP owner) from the arp its owner plays, as each of
///        its writers does first (seedArpRecord): a write then changes one setting of that arp, not of a default
///        record. Nothing for another group or an owner the song does not hold.
/// @param song    The song.
/// @param address The arp's group and owner.
void seedArpRecordAt(::Song& song, const project::SettingAddress& address);

/// @brief Gives @p clip the arp record @p record, and its arp plays it (silenced where the mode changes, restarted).
///        Nothing for a clip that is not an instrument clip or already holds it.
/// @param song   The song.
/// @param clip   The clip.
/// @param record The arp record, or none to hold none.
void put_clip_arp(::Song& song, ::Clip& clip, const std::optional<project::ArpRecord>& record);

/// @brief Makes the engine match @p clip's record (its DocClipFields), as an undo or redo restores it: the name and
///        direction copies, the MIDI program, the arp and the expression set's bend ranges, each written only where it
///        differs, as the setting appliers write them.
/// @param song The song.
/// @param clip The clip.
void project_clip_fields(::Song& song, ::Clip& clip);

/// @brief The expression set whose bend ranges the owner @p address names plays: a CLIP_VALUES clip's, a NOTE_ROW
///        row's, or a TRACK's clipless set. Null for another group, an owner the song does not hold, one with no set
///        yet, or a track with a clip (whose set the clip took).
/// @param song    The song.
/// @param address The clip's, row's or track's group and owner.
/// @return The set, or nullptr.
const ::ExpressionParamSet* expressionSetAt(::Song& song, const project::SettingAddress& address);

/// @brief Copy an arp setting's value onto @p arp, with the follow-ups its menu runs: the preset shown re-derived from
///        the modes, a chosen preset's modes set, the arp restarted when its pattern changes, a new note pattern for
///        the pattern note mode.
/// @param arp   The owner's arp.
/// @param owner Whose arp it is.
/// @param song  The song it plays in.
/// @param path  A path of the arp groups' table.
/// @param value The new value, in its file form.
/// @return Error::UNSPECIFIED for a host value where it is a param, or a value the path does not take.
Error applyArpSetting(::ArpeggiatorSettings& arp, const ArpOwner& owner, ::Song& song, std::string_view path,
                      const serialization::Value& value);

/// @brief Run @p change, which moves the part of @p clip's sample it plays (a marker, the direction), with the clip's
///        voice taken off the sample around it: the clusters the new part needs are claimed (enqueued, never a card
///        read on the UI's time), and a clip that was playing resumes from its play position.
/// @param clip   The audio clip.
/// @param song   The song it plays in.
/// @param change The change, typically an audio clip setting's Edit.
void withVoiceReseated(::AudioClip& clip, ::Song& song, const std::function<void()>& change);

/// @name An engine owner's address in @p song, or nullopt when it is not one of the song's
/// @{
std::optional<project::TrackAddress> trackAddressOf(::Output& output, ::Song& song);
std::optional<project::TrackAddress> trackAddressOf(::AudioOutput& output, ::Song& song);
std::optional<project::LaneAddress> laneAddressOf(::Drum& drum, ::Song& song);
std::optional<project::NoteRowAddress> noteRowAddressOf(::NoteRow& row, ::InstrumentClip& clip, ::Song& song);
std::optional<project::ClipAddress> audioClipAddressOf(::AudioClip& clip, ::Song& song);
std::optional<project::ClipAddress> clipAddressOf(::Clip& clip, ::Song& song);
std::optional<project::ClipAddress> clipAddressOf(::InstrumentClip& clip, ::Song& song);
/// @}

/// @brief Which of a track's two groups holds @p path: its identity (the name) or its instrument device.
/// @param path A path of either group.
/// @return SettingGroupId::TRACK or SettingGroupId::INSTRUMENT_DEVICE.
project::SettingGroupId trackGroupOf(std::string_view path);

} // namespace deluge::bridge
