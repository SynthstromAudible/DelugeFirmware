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

#include "base/error.h"
#include "definitions_cxx.hpp" // Error
#include "instruments/classic/codec.h"
#include "instruments/classic/sound_state.h"
#include "plugin/plugin.h"
#include "project/instrument_slot.h"
#include "serialization/firmware_version.h"
#include "serialization/value.h"

#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>

class Kit;
class Output;
class Song;
class Sound;

namespace deluge::bridge {

/// @brief Read a sound's element onto @p state as the firmware reads it: the plugin's decode, then the firmware that
/// wrote the element settles what it did not play (classic::settle_as_written). That firmware is the element's own
/// stamp (a preset's root holds one), else @p firmware. The engine's load and the model's decode both read a sound
/// this way.
///
/// @param element        The sound's element.
/// @param state          The state the read starts from, and its result.
/// @param tick_magnitude The input tick magnitude synced values are stored relative to.
/// @param firmware       The firmware of the document the element is part of.
/// @return Nothing, or why the plugin could not read the element.
[[nodiscard]] std::expected<void, deluge::plugin::StateError>
readSoundElement(const deluge::serialization::Value& element, deluge::instruments::classic::SoundState& state,
                 int32_t tick_magnitude, const FirmwareVersion& firmware);

/// @brief Make the slot @p address names hold what @p sound settled, and the sound play it there: its state moves into
/// a fresh slot of the owner's record, at @p song's input tick magnitude, and the sound binds to it. Nothing when the
/// sound plays this slot already, or the slot's owner has no record.
///
/// @param sound   The sound.
/// @param address The slot's address: a synth track's output or a sound kit row's drum.
/// @param song    The song the sound is part of.
void adoptSoundState(::Sound& sound, deluge::project::SlotAddress address, ::Song& song);

/// @brief The slot of @p sound when it is bound: a synth track's (its output's id) or a sound kit row's (its drum's
/// id).
///
/// @param sound The sound.
/// @return The slot's address, or nullopt when the sound is not bound.
[[nodiscard]] std::optional<deluge::project::SlotAddress> slotAddressOf(::Sound& sound);

/// @brief The sound whose slot @p address names, among the song's outputs and hibernating instruments and their kits'
/// sound drums, or nullptr.
///
/// @param song    The song to search.
/// @param address The slot's address.
/// @return The sound, or nullptr.
[[nodiscard]] ::Sound* soundAt(::Song& song, deluge::project::SlotAddress address);

/// @brief The kit among the song's outputs whose output id is @p id, or nullptr.
///
/// @param song The song to search.
/// @param id   The kit's output id.
/// @return The kit, or nullptr.
[[nodiscard]] ::Kit* kitAt(::Song& song, uint32_t id);

/// @brief @p tree with the leaf at @p path (slash-separated) set to @p leaf, maps along the way made as needed, every
/// other entry kept in order.
///
/// @param tree The tree to start from.
/// @param path The leaf's slash-separated path.
/// @param leaf The leaf value.
/// @return The new tree.
[[nodiscard]] deluge::serialization::Value withLeaf(const deluge::serialization::Value& tree, std::string_view path,
                                                    deluge::serialization::Value leaf);

/// @brief Take @p sound from its state to @p change's by difference: the setters of the entries it touched. The sound
/// plays its record's state, so the record holds the change once its setters have run.
///
/// @param sound  The sound.
/// @param change The state to reach and the entries the change touched.
/// @param song   The song the sound belongs to.
/// @return Error::UNSPECIFIED when an apply is refused, or (under the gates' audit) the runtime did not reach the
/// state.
Error commitState(::Sound& sound, const deluge::instruments::classic::SlotChange& change, ::Song& song);

/// @brief A check of the typed writes, for the gates: when enabled, each setting, DX patch or ranges write is also made
/// the old way (a setting through with_setting; a DX patch or ranges by encoding the state, writing the change into
/// the tree and decoding it), and each write whose state or touched entries differ is counted.
struct TypedWriteAudit {
	bool enabled{false};
	uint32_t writes{0};     ///< writes checked
	uint32_t mismatches{0}; ///< of them, those the old way reads differently
	std::string first;      ///< the first mismatch, for the failure message
};

/// @brief The process's audit of typed writes.
/// @return The audit.
TypedWriteAudit& typedWriteAudit();

/// @brief Whether this build carries the typed-write audit: the host builds the gates run (the harness, the scenes
/// specs, the simulator) do; the device image makes the typed writes alone.
#if defined(DELUGE_HOST)
inline constexpr bool kTypedWriteAuditBuilt = true;
#else
inline constexpr bool kTypedWriteAuditBuilt = false;
#endif

/// @brief Whether the audit checks the writes made now: built in, and enabled by a gate.
[[nodiscard]] inline bool typedWriteAuditOn() {
	return kTypedWriteAuditBuilt && typedWriteAudit().enabled;
}

/// @brief The encoded state the old way starts from when the audit is enabled, else nothing (and the caller builds no
/// changed tree).
///
/// @param sound The sound, before the change is committed.
/// @param slot  Its slot.
/// @return The sound's state encoded at the slot's magnitude, or nullopt.
[[nodiscard]] std::optional<deluge::serialization::Value>
typedWriteAuditBase(const ::Sound& sound, const deluge::project::InstrumentSlot& slot);

/// @brief Compare @p got with the old way's change: @p element (@p whole with the change written into it) decoded onto
/// the sound's state.
///
/// @param sound   The sound, before the change is committed.
/// @param slot    Its slot.
/// @param whole   typedWriteAuditBase's tree.
/// @param element @p whole changed the old way.
/// @param got     The typed write's change.
/// @param what    What was written, for the failure message.
void auditTypedWrite(const ::Sound& sound, const deluge::project::InstrumentSlot& slot,
                     const deluge::serialization::Value& whole, const deluge::serialization::Value& element,
                     const std::expected<deluge::instruments::classic::SlotChange, deluge::plugin::StateError>& got,
                     std::string_view what);

/// @brief Compare a setting's typed write, @p got, with the old way's, @p want (with_setting, or where the setting's
/// menu reshapes more, change_to of the reshaped state): the same state, with the entries whose typed fields changed;
/// or, where the old way loses a write the file cannot hold, its state with that one field written. Counted in the
/// audit when it is enabled.
///
/// @param before The sound's state before the write.
/// @param path   The setting's path.
/// @param value  The value written.
/// @param want   The old way's change.
/// @param got    The typed write's change.
void auditSettingWrite(const deluge::instruments::classic::SoundState& before, std::string_view path,
                       const deluge::serialization::Value& value,
                       const std::expected<deluge::instruments::classic::SlotChange, deluge::plugin::StateError>& want,
                       const std::expected<deluge::instruments::classic::SlotChange, deluge::plugin::StateError>& got);

/// @brief What loading made of @p sound's oscillators (clamped zones, found files, a made DX7 patch) recorded through
/// the Edits a gesture would make, its effects reprojected and its controls record set from its knobs, when it is
/// bound in @p song.
///
/// @param sound The sound.
/// @param song  The song.
void recordLoadedSound(::Sound& sound, ::Song& song);

/// @brief Every bound sound of @p output (a synth's, or a kit's sound drums) re-read into its record from the runtime:
/// what loading made of it (an end clamped to a sample's length, millisecond zones in samples,
/// a path found in another folder) becomes what the record and slot say.
///
/// @param output The output.
/// @param song   The song.
void recordLoadedOutput(::Output& output, ::Song& song);

/// @brief recordLoadedOutput for every output and hibernating instrument of @p song, once a load's samples are in.
///
/// @param song The song.
void recordLoadedSounds(::Song& song);

} // namespace deluge::bridge
