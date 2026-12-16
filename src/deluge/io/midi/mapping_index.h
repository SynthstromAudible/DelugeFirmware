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

#include "control/midi_dispatch.h"
#include "definitions_cxx.hpp"
#include "io/midi/mapping_index_stale.h"
#include "io/midi/midi_device.h"
#include "io/midi/midi_device_manager.h"
#include "midi/device.h"
#include "midi/protocol/expression_config.h"
#include "project/controller_mapping.h"
#include "project/mapping_table.h"
#include "project/midi_command.h"
#include "ui/controls/takeover.h"
#include "util/containers.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <ranges>
#include <tuple>
#include <utility>
#include <vector>

class Song;

namespace deluge::midi {

/// @brief What the legacy channel encoding adds to a channel or a zone for a control of @p kind: a CC's
/// `IS_A_CC`, a program change's `IS_A_PC`, a note's nothing.
[[nodiscard]] constexpr int32_t legacyKindOffset(control::ControlKind kind) {
	switch (kind) {
	case control::ControlKind::Cc:
		return IS_A_CC;
	case control::ControlKind::ProgramChange:
		return IS_A_PC;
	case control::ControlKind::Note:
	default:
		return 0;
	}
}

/// @brief A binding of the song's mapping table that incoming MIDI can trigger, its device resolved to a cable. A copy:
/// the index never reads the table after a rebuild, so a table write before the next rebuild leaves it intact.
struct IndexedEntry {
	project::MappingTarget target;
	uint8_t note_or_cc{0};
	bool relative{false}; ///< a knob's: it sends relative changes
	/// The cable the binding listens to when inputs are told apart by device: nullptr for any device, and
	/// MappingIndex::absentDevice() for a device the Deluge has no cable for, which no message arrives on.
	deluge::midi::Device* cable{};
	/// Any port of `cable`'s endpoint is heard (a reference saved without a port), as LearnedMIDI::any_port.
	bool any_port{false};
	/// Its place: a section's number, a clip's index in the session, a knob's place among its owner's table entries
	/// (table order, the order its hits are offered in), a row's place in its kit.
	uint32_t ordinal{0};
};

/// @brief The hits of a lookup, copied out of the index. Acting on a hit can reach a write that rebuilds the index, so
/// the dispatch collects a lookup's hits before it acts on any.
using IndexedHits = deluge::fast_vector<IndexedEntry>;

/// @brief What a rebuild of the index reads of a song: its bindings and what of it can be offered MIDI, copied, so the
/// index is built without holding the song (which the song's tick, on the audio tier, can change).
struct MappingSnapshot {
	/// A kit row of a playing kit: its id, its kit's id and its place in the kit.
	struct Row {
		uint32_t drum;
		uint32_t kit;
		uint32_t ordinal;
	};
	std::vector<project::Mapping> entries;                   ///< the table's, in its order
	std::vector<uint32_t> outputs;                           ///< the playing outputs' ids
	std::vector<Row> rows;                                   ///< the playing kits' rows
	std::vector<std::pair<uint32_t, uint32_t>> sessionClips; ///< each session clip's id and session index

	/// @brief Make room in the lists of what can be offered MIDI for as many as @p like's hold, and some more, so a
	/// copy of a song that has not grown much since @p like does not allocate.
	/// @param like An earlier snapshot's lists, as sizes: outputs, rows, session clips.
	void reserveLike(const std::array<size_t, 3>& like);

	/// @brief The sizes of the lists of what can be offered MIDI, for reserveLike().
	/// @return Outputs, rows, session clips.
	[[nodiscard]] std::array<size_t, 3> sizes() const { return {outputs.size(), rows.size(), sessionClips.size()}; }

	/// @brief Copy what of @p song can be offered MIDI: its playing outputs, their kits' rows and its session clips.
	/// Only walks and copies: run it with the render excluded, as the song's tick can splice those lists.
	/// @param song The song.
	void copyOwners(::Song& song);

	/// @brief Copy @p table's entries. The render never writes the current song's table (it holds its writes for the
	/// app loop), so this runs with the render going.
	/// @param table The song's mapping table.
	void copyEntries(const project::MappingTable& table);
};

/// @brief The song's MIDI bindings, ready for incoming MIDI to find what it triggers without scanning every owner.
///
/// Each source names its channel or zone and note or CC exactly as LearnedMIDI matches them. A device is resolved once,
/// at rebuild; whether inputs are told apart by device, and a cable's MPE zones, are read when a message is matched.
/// The entries are copies, so a table write leaves the index safe to read but stale until it is rebuilt.
class MappingIndex {
private:
	/// A section's or a session clip's command. Sorted by channel, then rank: sections by number, then clips by session
	/// index descending.
	struct Command {
		int32_t channel;
		uint32_t rank;
		IndexedEntry entry;
	};
	/// A learned knob. Sorted by channel, owner, then its place in the owner's list.
	struct Knob {
		uint8_t channel;
		project::ControlsAddress owner;
		IndexedEntry entry;
		project::MidiCommand source; ///< what it is learned to, which its takeover state is kept by
	};
	/// A kit row's input or mute. Sorted by kit, channel, the row's place, then input before mute.
	struct Lane {
		uint32_t kit;
		int32_t channel;
		bool mute;
		IndexedEntry entry;
	};

public:
	/// @brief The cable an entry names when its device is one the Deluge has no cable for. Never dereferenced.
	[[nodiscard]] static deluge::midi::Device* absentDevice();

	/// @brief Index a song's bindings from @p snapshot of it. A source's device is resolved to its cable. A binding
	/// whose owner hibernates or is not in the song is left out, as is a clip's that is not in the session, a track's
	/// input (which its instrument matches for itself) and an entry with no source. Reads only @p snapshot and the
	/// device list.
	/// @param snapshot The song's bindings and what of it can be offered MIDI; its lists are sorted here.
	void rebuild(MappingSnapshot snapshot);

	/// @brief Forget every entry.
	void clear();

	/// @brief Call @p fn with each section's launch command (by section, ascending) and then each session clip's mute
	/// command (by session index, descending) that @p control from @p from triggers: a binding on its raw channel or,
	/// when it has one, its zone (each in the legacy encoding for its kind) with its number, as
	/// LearnedMIDI::equalsNoteOrCC matches them.
	/// A target is offered once per binding that answers: today's tables hold one source per section or clip, so once;
	/// a table that let one target hold a binding on a channel and another on its zone would offer it twice (a clip
	/// toggled twice), and must merge such duplicates here.
	/// @param from    The cable the MIDI came from.
	/// @param control The control: a note, CC or program change on a raw channel, with its MPE zone if it has one.
	/// @param fn      Called with each IndexedEntry hit, in that order.
	template <class Fn>
	void forEachCommand(deluge::midi::GroupRef from, const control::Control& control, Fn&& fn) const {
		const int32_t offset = legacyKindOffset(control.kind);
		const auto on = [&](int32_t code) {
			return std::ranges::subrange{std::ranges::equal_range(commands_, code, {}, &Command::channel)};
		};
		const auto raw = on(control.channel + offset);
		const auto zone = control.zone ? on(*control.zone + offset) : std::ranges::subrange{raw.end(), raw.end()};
		// The two codes' bindings, each in rank order, merged: an entry sits under one code, so no entry is offered
		// twice
		auto a = raw.begin();
		auto b = zone.begin();
		const auto offer = [&](auto& it) {
			if (it->entry.note_or_cc == control.number && fromDevice(it->entry, from.device())) {
				fn(it->entry);
			}
			++it;
		};
		while (a != raw.end() || b != zone.end()) {
			if (b == zone.end() || (a != raw.end() && a->rank < b->rank)) {
				offer(a);
			}
			else {
				offer(b);
			}
		}
	}

	/// @brief Call @p fn with each of @p owner's learned knobs, in its list's order, that a CC (or, as 128, a pitch
	/// bend) @p cc from @p from on @p channel moves, as LearnedMIDI::equalsNoteOrCC matches it.
	/// @param owner   Whose knobs.
	/// @param from    The cable the MIDI came from.
	/// @param channel The incoming channel.
	/// @param cc      The CC number, or 128 for pitch bend.
	/// @param fn      Called with each IndexedEntry hit, in that order.
	template <class Fn>
	void forEachKnob(const project::ControlsAddress& owner, deluge::midi::GroupRef from, int32_t channel, int32_t cc,
	                 Fn&& fn) const {
		forEachKnobWithSource(owner, from, channel, cc,
		                      [&](const IndexedEntry& entry, const project::MidiCommand& /*source*/) { fn(entry); });
	}

	/// @brief Whether any owner has a learned knob that a CC (or, as 128, a pitch bend) @p cc from @p from on
	/// @p channel moves, as forEachKnob matches it.
	/// @param from    The cable the MIDI came from.
	/// @param channel The incoming channel.
	/// @param cc      The CC number, or 128 for pitch bend.
	/// @return True if one does.
	[[nodiscard]] bool anyKnob(deluge::midi::GroupRef from, int32_t channel, int32_t cc) const {
		const auto [first, last] =
		    std::ranges::equal_range(knobs_, channel, {}, [](const Knob& k) { return int32_t{k.channel}; });
		return std::ranges::any_of(
		    first, last, [&](const Knob& k) { return k.entry.note_or_cc == cc && fromDevice(k.entry, from.device()); });
	}

	/// @brief As forEachKnob, with each hit's source too: what the knob is learned to, which its takeover state is kept
	/// by.
	/// @param fn Called with each IndexedEntry hit and its source, in order.
	template <class Fn>
	void forEachKnobWithSource(const project::ControlsAddress& owner, deluge::midi::GroupRef from, int32_t channel,
	                           int32_t cc, Fn&& fn) const {
		const auto key = std::tuple{channel, owner.kind, owner.id};
		const auto [first, last] = std::ranges::equal_range(
		    knobs_, key, {}, [](const Knob& k) { return std::tuple{int32_t{k.channel}, k.owner.kind, k.owner.id}; });
		for (auto it = first; it != last; ++it) {
			if (it->entry.note_or_cc == cc && fromDevice(it->entry, from.device())) {
				fn(it->entry, it->source);
			}
		}
	}

	/// @brief Call @p fn, row by row of kit @p kit_id in its order, with the row's input when a note @p note from
	/// @p from on @p channel sounds it, else with its mute command when that note matches it. A row's input matches as
	/// LearnedMIDI::equalsNoteOrCCAllowMPE does: @p channel taken to its MPE zone on @p from's input port, and only
	/// from a named device. Its mute matches as LearnedMIDI::equalsNoteOrCC does.
	/// @param kit_id  The kit's output id.
	/// @param from    The cable the MIDI came from.
	/// @param channel The incoming channel.
	/// @param note    The incoming note.
	/// @param fn      Called with each IndexedEntry hit (a LaneInputTarget's or a DrumMuteTarget's), in that order. A
	/// mute
	///                hit is offered whatever the message: the caller acts on it only for a note-on and only when the
	///                kit has a clip, as Kit::offerReceivedNote does.
	template <class Fn>
	void forEachLaneMatch(uint32_t kit_id, deluge::midi::GroupRef from, int32_t channel, int32_t note, Fn&& fn) const {
		const int32_t zone = ::channelOrZone(from.group().zones(deluge::midi::Direction::In), channel);
		const auto [inFirst, inLast] = laneRange(kit_id, zone);
		const auto [muteFirst, muteLast] = laneRange(kit_id, channel);
		auto nextInput = [&](auto it) {
			// An input learned from any device sounds no row: LearnedMIDI::equalsChannelAllowMPE refuses a command with
			// no cable.
			while (it != inLast
			       && (it->mute || it->entry.cable == nullptr || it->entry.note_or_cc != note
			           || !fromDevice(it->entry, from.device()))) {
				++it;
			}
			return it;
		};
		auto nextMute = [&](auto it) {
			while (it != muteLast
			       && (!it->mute || it->entry.note_or_cc != note || !fromDevice(it->entry, from.device()))) {
				++it;
			}
			return it;
		};
		auto in = nextInput(inFirst);
		auto mute = nextMute(muteFirst);
		while (in != inLast || mute != muteLast) {
			if (mute == muteLast || (in != inLast && in->entry.ordinal <= mute->entry.ordinal)) {
				// A row its input sounds is not muted by the same note.
				if (mute != muteLast && mute->entry.ordinal == in->entry.ordinal) {
					mute = nextMute(++mute);
				}
				fn(in->entry);
				in = nextInput(++in);
			}
			else {
				fn(mute->entry);
				mute = nextMute(++mute);
			}
		}
	}

private:
	/// @brief Whether a binding listening to @p entry's device hears MIDI from @p from, as LearnedMIDI::equalsCable has
	/// it.
	static bool fromDevice(const IndexedEntry& entry, const deluge::midi::Device& from) {
		if (!MIDIDeviceManager::differentiatingInputsByDevice) {
			return true;
		}
		// An absent device is a tag, not a device to read: no message arrives on it
		return entry.cable != absentDevice() && matches_input(entry.cable, entry.any_port, from);
	}

	[[nodiscard]] std::ranges::subrange<std::vector<Lane>::const_iterator> laneRange(uint32_t kit,
	                                                                                 int32_t channel) const {
		return std::ranges::equal_range(lanes_, std::tuple{kit, channel}, {},
		                                [](const Lane& l) { return std::tuple{l.kit, l.channel}; });
	}

	std::vector<Command> commands_;
	std::vector<Knob> knobs_;
	std::vector<Lane> lanes_;
};

/// @brief The index of the current song's bindings.
MappingIndex& mappingIndex();

/// @brief The takeover state of the current song's learned knobs, kept beside its index. App loop only: the render's
/// table writes reach it only when the app loop applies them (bridge::applyPendingMappingOps). Emptied at the first
/// call after another song is made current (markSongChanged), and when the current song's mappings are loaded.
ui::controls::TakeoverStore& takeoverStore();

/// @brief [task] Bring the index into line with @p song's mapping table, when @p song is the current song. Excludes the
/// render only while it applies the table writes the render held (bridge::applyPendingMappingOps) and copies the
/// outputs, rows and session clips it reads of the song, into lists sized from the last rebuild; copies the table
/// after, with the render going, then builds and swaps the index in. Allocates: never from the audio tier, where
/// markMappingIndexStale() stands in for it.
/// @param song The song whose table changed.
void rebuildMappingIndex(::Song& song);

/// @brief [task] Act on what was marked since the last refresh: apply the table writes the render held (see
/// bridge::applyPendingMappingOps); when the devices changed, project the current song's bindings naming a hosted
/// device again (a device entry made since resolves them to its cable); then rebuild the index from the current song.
/// With no current song the marks wait. Run on the app loop, each turn of the MIDI routine and before an incoming
/// message is matched.
void refreshMappingIndex();

} // namespace deluge::midi
