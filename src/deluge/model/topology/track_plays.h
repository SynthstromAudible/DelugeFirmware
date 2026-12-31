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

#include "definitions_cxx.hpp"
#include "model/topology/drum_plays.h"
#include "model/topology/output_plays.h"
#include "modulation/arpeggiator.h"

import std.compat;

class Drum;
class Output;
class Song;

namespace deluge::model {

/// @brief [interaction] What the render plays from @p output, built from @p song's records alone.
/// @param song   The song @p output is listed in: its records name the track an audio track records from, and which
///               audio tracks monitor @p output.
/// @param output A listed output, bound to its record.
[[nodiscard]] OutputPlays plays_from_records(::Song& song, const ::Output& output);

/// @brief [interaction] What the render plays from @p drum, built from its record alone: the record's arp applied to
///        the arp a row of its type starts with (new_row_arp), or that arp where the record holds none.
/// @param drum A kit row bound to its record.
[[nodiscard]] DrumPlays plays_from_records(const ::Drum& drum);

/// @brief [interaction] The arp @p drum's record holds, on the arp a row of its type starts with (new_row_arp): what
///        the render plays from the drum's next take, and what an off-render read of its arp's settings reads.
/// @param drum A kit row bound to its record.
[[nodiscard]] ArpeggiatorSettings recorded_arp(const ::Drum& drum);

/// @brief [interaction] The arp a new kit row of @p type plays before anything is written to it: the arp its type
///        constructs (a gate row's kGateRowArpOctaves), whose sync level follows the song being loaded, else the
///        current song (the ArpeggiatorSettings constructor). It draws no note pattern: building plays leaves the
///        patterns later arps draw as they were.
[[nodiscard]] ArpeggiatorSettings new_row_arp(DrumType type);

struct TrackTable;

/// @brief [interaction] An output's or a drum's record was written, restored or erased (the stores' written
///        callbacks, Song::Song): what the render plays from it may have changed, so the next pass builds the table.
///        A write to another song's records marks it too; the rebuild it costs changes nothing.
void note_plays_written() noexcept;

/// @brief [interaction] A table of @p song is being built: it reads every record written so far. Another song's (an
///        incoming one's) leaves the mark for the current song's.
void note_plays_built(const ::Song& song) noexcept;

/// @brief [interaction] Whether an output's or a kit row's record was written since the last table was built: the
///        table must be built again. Its outputs and rows are kept equal to the lists by the topology generation.
/// @param song The current song.
/// @return False when no table is @p song's (the generation's refresh builds one).
[[nodiscard]] bool records_changed(const ::Song& song) noexcept;

/// @brief [audio], or [interaction] with the render held off: every output and kit row @p table names plays its
///        plays from here on (Output::playFrom, Drum::playFrom). A value copy of each entry whose stamp the object did
///        not last take (TrackEntry::plays_stamp): it allocates nothing and takes no count.
/// @param table The table the render now reads.
void apply_plays(const TrackTable& table) noexcept;

#ifdef DELUGE_HOST
/// @brief How many outputs' and kit rows' plays apply_plays() has copied: an entry whose plays the object already
///        plays is skipped.
[[nodiscard]] uint32_t plays_applied() noexcept;

/// @brief What the render plays from @p output today: its engine fields.
[[nodiscard]] OutputPlays plays_from_engine(::Output& output);
/// @brief What the render plays from @p drum today: its engine fields.
[[nodiscard]] DrumPlays plays_from_engine(::Drum& drum);

/// @brief One value the records would play otherwise than the engine does.
struct PlaysMismatch {
	std::string owner; ///< "output <id>" or "drum <id>".
	std::string field; ///< The value's name.
};

/// @brief Every value of @p song's listed tracks, and of their kits' rows, that the records would play otherwise
///        than the engine does. A listed track or row with no record is one: "<owner>:record".
[[nodiscard]] std::vector<PlaysMismatch> audit_plays(::Song& song);
#endif

} // namespace deluge::model

#ifdef DELUGE_HOST
/// @brief Audit the current song's plays (deluge::model::audit_plays) and print
///        `PLAYS-RECORD-AUDIT <scene> mismatch=<n> first=<owner>:<field>`.
/// @param scene The scene or run the line names.
/// @return The mismatches found; 0 with no current song.
extern "C" uint32_t deluge_plays_record_audit(const char* scene);
#endif
