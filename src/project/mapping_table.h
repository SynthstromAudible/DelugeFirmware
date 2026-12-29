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

#include "project/controller_mapping.h"
#include "project/midi_command.h"
#include "project/model_memory.h"
#include "project/param_address.h"
#include "project/record_store.h"
#include "project/shared.h"

import std.compat;
import deluge.serialization.schema;

namespace deluge::project {

/// @brief A param of an owner's controls: the knob turns that param. The param names its space, so a learned
/// expression dimension or CC number is a different target from the engine param with the same id.
struct OwnerParamTarget {
	ControlsAddress owner;
	ParamTarget param{}; ///< ENGINE space for every knob a song file names
	bool operator==(const OwnerParamTarget&) const = default;
};
/// @brief A clip's mute toggle, by the clip's id.
struct ClipMuteTarget {
	uint32_t clip_id{0};
	bool operator==(const ClipMuteTarget&) const = default;
};
/// @brief A kit row's mute toggle, by the drum's id.
struct DrumMuteTarget {
	uint32_t drum_id{0};
	bool operator==(const DrumMuteTarget&) const = default;
};
/// @brief A section's launch command, by section number.
struct SectionLaunchTarget {
	uint8_t section{0};
	bool operator==(const SectionLaunchTarget&) const = default;
};
/// @brief The MIDI input that plays an output, by the output's id.
struct TrackInputTarget {
	uint32_t output_id{0};
	bool operator==(const TrackInputTarget&) const = default;
};
/// @brief The MIDI input that plays a kit row, by the drum's id.
struct LaneInputTarget {
	uint32_t drum_id{0};
	bool operator==(const LaneInputTarget&) const = default;
};

/// @brief What a learned MIDI command controls.
using MappingTarget = std::variant<OwnerParamTarget, ClipMuteTarget, DrumMuteTarget, SectionLaunchTarget,
                                   TrackInputTarget, LaneInputTarget>;

/// @brief One learned binding: a source command and what it controls.
struct Mapping {
	MidiCommand source;
	MappingTarget target;
	bool relative{false}; ///< OwnerParamTarget only: the knob sends relative changes
	/// Keys a document held here that this firmware does not know, written back unchanged.
	serialization::schema::Extras extras;
	bool operator==(const Mapping&) const = default;
};

/// @brief Every MIDI-learned binding of a song.
///
/// A param may have several knobs; every other target kind holds at most one source.
///
/// Entry order is the order bindings were learned or loaded, and nothing sorts it. A song save writes each owner's
/// entries in table order, so a reload reads them back in the order the save wrote them, grouped by owner. Whole-table
/// equality compares entries in order: a table after runtime learns can differ from the same song reloaded while
/// holding the same bindings.
class MappingTable {
public:
	/// The table's entries, as one version.
	using Entries = std::vector<Mapping, ModelAllocator<Mapping>>;
	/// @brief What runs before the entries are written or restored (NotedRecord::Noted).
	using Noted = NotedRecord<Entries>::Noted;

	/// @brief As above, the entries' version noted first by @p by.
	Mapping& learn(Mapping mapping, const Noted& by);
	/// @return Whether learn(@p mapping) would change nothing: the table holds it already, as learn() would leave it.
	[[nodiscard]] bool holds(const Mapping& mapping) const;
	/// @brief As above, the entries' version noted first by @p by.
	void restore(Mapping mapping, const Noted& by);
	/// @brief As above, the entries' version noted first by @p by.
	Mapping& relearn(const MidiCommand& old_source, Mapping mapping, const Noted& by);
	/// @brief As above, the entries' version noted first by @p by.
	size_t unlearn(const MappingTarget& target, const Noted& by);
	/// @brief The entry @p target has: for a OwnerParamTarget, the first such knob; for any other kind, its only one.
	/// @param target What to look up.
	/// @return The entry, or nullptr.
	[[nodiscard]] const Mapping* find(const MappingTarget& target) const;
	/// @brief As above, the entries' version noted first by @p by.
	void retarget_output(uint32_t from, uint32_t to, const Noted& by);
	/// @brief As above, the entries' version noted first by @p by.
	void copy_params(uint32_t from, uint32_t to, const Noted& by);
	/// @brief As above, the entries' version noted first by @p by.
	void copy_clip_mute(uint32_t from, uint32_t to, const Noted& by);
	/// @brief As above, the entries' version noted first by @p by.
	void set_params(ControlsAddress owner, std::span<const Mapping> knobs, const Noted& by);
	/// @brief @p owner's knobs, in table order.
	/// @param owner Whose knobs.
	/// @return Copies of its OwnerParamTarget entries.
	[[nodiscard]] std::vector<Mapping> params_of(ControlsAddress owner) const;
	/// @brief As above, the entries' version noted first by @p by.
	void forget_clip(uint32_t clip_id, const Noted& by);
	/// @brief As above, the entries' version noted first by @p by.
	void forget_drum(uint32_t drum_id, const Noted& by);
	/// @brief As above, the entries' version noted first by @p by.
	void forget_output(uint32_t output_id, const Noted& by);

	/// @brief As above, the entries' version noted first by @p by.
	void set_relative(size_t index, bool relative, const Noted& by);

	/// @brief Every entry, in table order. Read-only: the table's own writes keep one source per target.
	/// @return The entries.
	[[nodiscard]] std::span<const Mapping> entries() const { return list(); }

	/// @return The entries as they stand: a version a copy of the table, or an undo, holds while the table is written.
	[[nodiscard]] Shared<Entries> version() const { return entries_.version(); }

	/// @brief As above, the entries' version noted first by @p by.
	void restore_version(Shared<Entries> entries, const Noted& by);

	bool operator==(const MappingTable& other) const { return std::ranges::equal(entries(), other.entries()); }

private:
	/// @return The list: none, after the table was moved from, reads as an empty one.
	[[nodiscard]] const Entries& list() const;

	/// Holds a list, but for a table moved from, whose next write makes one. A copy of the table shares it until either
	/// side writes it; a reference into it (learn, relearn) is good until the table is next written.
	NotedRecord<Entries> entries_{Shared<Entries>::make()};
};

} // namespace deluge::project
