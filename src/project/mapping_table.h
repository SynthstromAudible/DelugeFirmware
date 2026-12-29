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

	/// @brief Learn @p mapping. A OwnerParamTarget replaces the entry whose source and target are both equal to its
	/// own, devices compared exactly, else is appended; its relative flag is set unless the source is a pitch bend
	/// (note_or_cc 128). Any other kind replaces that target's entry whatever its source, else is appended.
	///
	/// A menu's knob learn matches the knob it replaces by how MIDI is heard, which a device reference alone cannot
	/// decide; that caller finds the knob itself and uses relearn().
	/// @param mapping The binding to learn.
	/// @return The entry that now holds it.
	DELUGE_UNNOTED_ENTRY Mapping& learn(Mapping mapping) { return learn(std::move(mapping), entries_.installed()); }
	/// @brief As above, the entries' version noted first by @p by.
	Mapping& learn(Mapping mapping, const Noted& by);
	/// @return Whether learn(@p mapping) would change nothing: the table holds it already, as learn() would leave it.
	[[nodiscard]] bool holds(const Mapping& mapping) const;
	/// @brief Append @p mapping as it is, after the last: for a reader restoring a table it wrote, whose entries are
	/// already what learning made them.
	/// @param mapping The mapping.
	DELUGE_UNNOTED_ENTRY void restore(Mapping mapping) { restore(std::move(mapping), entries_.installed()); }
	/// @brief As above, the entries' version noted first by @p by.
	void restore(Mapping mapping, const Noted& by);
	/// @brief Learn @p mapping, a OwnerParamTarget, in place of the entry for the same target whose source is
	/// @p old_source, keeping that entry's place in the table; learn() it when there is no such entry. Its relative
	/// flag is set as learn() sets it. When another knob of the target now has the same source, the two become one, at
	/// the earlier of their places.
	/// @param old_source The source of the knob it replaces.
	/// @param mapping    The binding to learn.
	/// @return The entry that now holds it.
	DELUGE_UNNOTED_ENTRY Mapping& relearn(const MidiCommand& old_source, Mapping mapping) {
		return relearn(old_source, std::move(mapping), entries_.installed());
	}
	/// @brief As above, the entries' version noted first by @p by.
	Mapping& relearn(const MidiCommand& old_source, Mapping mapping, const Noted& by);
	/// @brief Remove every entry for @p target (for a OwnerParamTarget: every knob on that param of that owner).
	/// @param target What to unlearn.
	/// @return How many entries were removed.
	DELUGE_UNNOTED_ENTRY size_t unlearn(const MappingTarget& target) { return unlearn(target, entries_.installed()); }
	/// @brief As above, the entries' version noted first by @p by.
	size_t unlearn(const MappingTarget& target, const Noted& by);
	/// @brief The entry @p target has: for a OwnerParamTarget, the first such knob; for any other kind, its only one.
	/// @param target What to look up.
	/// @return The entry, or nullptr.
	[[nodiscard]] const Mapping* find(const MappingTarget& target) const;
	/// @brief Move every entry owned by output @p from (its params, its input) to output @p to. @p to's own such
	/// entries are dropped first.
	/// @param from The output whose entries move.
	/// @param to The output that takes them.
	DELUGE_UNNOTED_ENTRY void retarget_output(uint32_t from, uint32_t to) {
		retarget_output(from, to, entries_.installed());
	}
	/// @brief As above, the entries' version noted first by @p by.
	void retarget_output(uint32_t from, uint32_t to, const Noted& by);
	/// @brief Make output @p to's param entries copies of output @p from's: @p to's own are dropped first.
	/// @param from The source output.
	/// @param to The output that gets copies.
	DELUGE_UNNOTED_ENTRY void copy_params(uint32_t from, uint32_t to) { copy_params(from, to, entries_.installed()); }
	/// @brief As above, the entries' version noted first by @p by.
	void copy_params(uint32_t from, uint32_t to, const Noted& by);
	/// @brief Make clip @p to's mute entry a copy of clip @p from's, or none when @p from has none.
	/// @param from The source clip.
	/// @param to The clip that gets the copy.
	DELUGE_UNNOTED_ENTRY void copy_clip_mute(uint32_t from, uint32_t to) {
		copy_clip_mute(from, to, entries_.installed());
	}
	/// @brief As above, the entries' version noted first by @p by.
	void copy_clip_mute(uint32_t from, uint32_t to, const Noted& by);
	/// @brief Make @p owner's knobs @p knobs, in that order: they take the place of the owner's first knob, or go at
	/// the end when it has none. Each is taken as given (its relative flag included); every other entry stays where it
	/// is.
	/// @param owner Whose knobs these are.
	/// @param knobs The owner's knobs; each must be a OwnerParamTarget of @p owner.
	DELUGE_UNNOTED_ENTRY void set_params(ControlsAddress owner, std::span<const Mapping> knobs) {
		set_params(owner, knobs, entries_.installed());
	}
	/// @brief As above, the entries' version noted first by @p by.
	void set_params(ControlsAddress owner, std::span<const Mapping> knobs, const Noted& by);
	/// @brief @p owner's knobs, in table order.
	/// @param owner Whose knobs.
	/// @return Copies of its OwnerParamTarget entries.
	[[nodiscard]] std::vector<Mapping> params_of(ControlsAddress owner) const;
	/// @brief Drop every entry that targets clip @p clip_id.
	DELUGE_UNNOTED_ENTRY void forget_clip(uint32_t clip_id) { forget_clip(clip_id, entries_.installed()); }
	/// @brief As above, the entries' version noted first by @p by.
	void forget_clip(uint32_t clip_id, const Noted& by);
	/// @brief Drop every entry that targets drum @p drum_id (its mute, its input, its params).
	DELUGE_UNNOTED_ENTRY void forget_drum(uint32_t drum_id) { forget_drum(drum_id, entries_.installed()); }
	/// @brief As above, the entries' version noted first by @p by.
	void forget_drum(uint32_t drum_id, const Noted& by);
	/// @brief Drop every entry that targets output @p output_id (its params, its input).
	DELUGE_UNNOTED_ENTRY void forget_output(uint32_t output_id) { forget_output(output_id, entries_.installed()); }
	/// @brief As above, the entries' version noted first by @p by.
	void forget_output(uint32_t output_id, const Noted& by);

	/// @brief Set the relative flag of the knob at @p index: a value only an absolute controller sends showed it is not
	/// relative. The table's one in-place write: it changes no source or target, so it keeps one source per target.
	/// @param index    The knob's place in entries().
	/// @param relative The flag.
	DELUGE_UNNOTED_ENTRY void set_relative(size_t index, bool relative) {
		set_relative(index, relative, entries_.installed());
	}
	/// @brief As above, the entries' version noted first by @p by.
	void set_relative(size_t index, bool relative, const Noted& by);

	/// @brief Every entry, in table order. Read-only: the table's own writes keep one source per target.
	/// @return The entries.
	[[nodiscard]] std::span<const Mapping> entries() const { return list(); }

	/// @return The entries as they stand: a version a copy of the table, or an undo, holds while the table is written.
	[[nodiscard]] Shared<Entries> version() const { return entries_.version(); }

	/// @brief The table holds @p entries from now on.
	/// @param entries A version of a table's entries (version()); an empty one empties the table.
	DELUGE_UNNOTED_ENTRY void restore_version(Shared<Entries> entries) {
		restore_version(std::move(entries), entries_.installed());
	}
	/// @brief As above, the entries' version noted first by @p by.
	void restore_version(Shared<Entries> entries, const Noted& by);

	bool operator==(const MappingTable& other) const { return std::ranges::equal(entries(), other.entries()); }

	/// @brief @p noted runs before each write and restore of the entries. A copy of the table carries none.
	/// @return The hook it replaces.
	Noted on_noted(Noted noted) noexcept { return entries_.on_noted(noted); }

private:
	/// @return The list: none, after the table was moved from, reads as an empty one.
	[[nodiscard]] const Entries& list() const;

	/// Holds a list, but for a table moved from, whose next write makes one. A copy of the table shares it until either
	/// side writes it; a reference into it (learn, relearn) is good until the table is next written.
	NotedRecord<Entries> entries_{Shared<Entries>::make()};
};

} // namespace deluge::project
