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

#include "definitions.h"
#include "libdeluge/system.h"
#include "model/topology/drum_plays.h"
#include "model/topology/instance_list.h"
#include "model/topology/output_plays.h"
#include "model/topology/topology_snapshot.h"
#include "project/topology/ids.h"

import std.compat;

class Drum;
class Kit;
class Output;
class Song;

namespace deluge::model {

/// @brief One track as both tiers read it: its arrangement instances, each with its clip resolved, and a kit's rows.
struct TrackEntry {
	project::TrackId id{};                  ///< The track's id: its output's.
	Output* runtime{nullptr};               ///< The output that plays them.
	std::vector<InstanceView> views;        ///< Its instances, by position.
	std::vector<Drum*> rows;                ///< A kit's rows' drums, in the records' order; empty for any other device.
	std::vector<project::KitRowId> row_ids; ///< Each of rows' kit row, at the same index.
	OutputPlays plays; ///< What the render plays from the output once it takes the table (apply_plays()).
	std::vector<DrumPlays> row_plays; ///< What the render plays from each of rows, at the same index.
	/// plays' stamp: the newest table's when the plays equal its entry's for the output, else a new one, never 0 in a
	/// built table. An output that last took this stamp already plays them, so apply_plays() skips it; 0 is never
	/// skipped.
	uint32_t plays_stamp{0};
	std::vector<uint32_t> row_stamps; ///< Each of row_plays' stamp, at the same index, as plays_stamp.

	/// @brief The drum of @p row.
	/// @param row A kit row's id.
	/// @return Its drum, or nullptr when the table holds no such row.
	[[nodiscard]] Drum* drum_of(project::KitRowId row) const noexcept;
};

/// @brief Every track's arrangement instances, published whole. Immutable once built.
struct TrackTable {
	std::vector<TrackEntry> tracks; ///< In the song's output order.
	const ::Song* song{nullptr};    ///< The song it was built from.

	/// @brief @p output's instances.
	/// @param output An output of the table's song.
	/// @return Its instances, or an empty span when the table has no track for it.
	[[nodiscard]] std::span<const InstanceView> of(const Output& output) const noexcept;

	/// @brief @p output's track.
	/// @param output An output.
	/// @return Its track, or nullptr when the table has none for it (an output that joined the list since).
	[[nodiscard]] const TrackEntry* find(const Output& output) const noexcept;

	/// @brief @p output's track, the search starting at @p cursor and leaving it past the track found: a walk over the
	///        outputs in list order finds each at once.
	/// @param output An output.
	/// @param cursor Where to start; moved past the track found.
	/// @return Its track, or nullptr.
	[[nodiscard]] const TrackEntry* find(const Output& output, std::size_t& cursor) const noexcept;
};

/// @brief [interaction] Builds @p song's table from its instance store and publishes it, retiring the one it replaces
///        through the engine's retire list. On a failure to allocate, the table is withdrawn: readers read the records.
///        Called at the end of the outermost RecordOperation, at load, and when a retire takes an output or clip the
///        table may name.
/// @param song The current song.
void publish_tracks(::Song& song) noexcept;

/// @brief [interaction] Builds @p song's table and holds it for the pass's batch (RowPublishing::publish()), which
///        stages it; the render takes it with the batch. A newer one replaces it. Out of memory, it publishes as
///        publish_tracks() does, which withdraws the table.
/// @param song The current song.
void stage_tracks(::Song& song) noexcept;

/// @brief [interaction] After an output's or a kit row's record was written (records_changed()): stages @p song's table
///        as stage_tracks() does when the plays the records give differ from its newest table's, and otherwise only
///        clears the mark, so a write that changes nothing the render plays (a row's selection, a default velocity)
///        builds, stages and takes nothing.
/// @param song The current song, which has a table.
void stage_changed_tracks(::Song& song) noexcept;

/// @return [interaction] Whether a table of @p song waits for its pass's batch.
[[nodiscard]] bool held_tracks_for(const ::Song& song) noexcept;

/// @return [interaction] Whether the staged slot is free for @p song's batch: nothing staged, or @p song's.
[[nodiscard]] bool tracks_slot_free_for(const ::Song& song) noexcept;

/// @brief [interaction] Room for stage_held_tracks().
/// @throws The allocator's exception when there is no room on the retire list.
void reserve_held_tracks();

/// @brief [interaction] Stages the held table for the batch about to be staged. Room: reserve_held_tracks().
/// @return Whether a table was held.
[[nodiscard]] bool stage_held_tracks() noexcept;

/// @brief [audio], or [interaction] with the render held off: a batch carrying a table of @p song is taken, and the
///        table with it. One the slot cannot take is counted (host builds) and noted as a change, for the next pass to
///        rebuild; the render keeps the one it has.
void take_staged_tracks(const ::Song& song) noexcept;

/// @brief [interaction] Withdraws a staged table whose batch was withdrawn.
void discard_staged_tracks();

/// @brief [interaction] Lets the held table go, noting a change so the next pass builds it again.
void drop_held_tracks() noexcept;

/// @brief [interaction] Lets the held table go if it names @p object (a drum, an output, a clip or a song), which is
///        leaving: one that does not stays the newest.
void drop_held_tracks_naming(const void* object) noexcept;

/// @brief [interaction] Lets a held table of a song other than @p song go: it was built for a song no longer current,
///        and is never staged with @p song's batch.
void drop_held_tracks_not_of(const ::Song& song) noexcept;

/// @return [either tier] Whether a table newer than the published one waits, held or staged.
[[nodiscard]] bool tracks_behind_newest() noexcept;

/// @brief [interaction] The newest table of @p song: the held one, else the staged one, else the published one. A held
///        table is freed at once when a newer build replaces it (the render never reads it), so a reader must not keep
///        a span or list from it across a RecordOperation's end or a pass's refresh.
[[nodiscard]] const TrackTable* newest_tracks(const ::Song& song) noexcept;

/// @brief [interaction] Withdraws the published table, retiring it: its song is going.
void clear_published_tracks() noexcept;

/// @brief [audio] [interaction] The table published last.
/// @return The table, or nullptr when none is published.
[[nodiscard]] const TrackTable* published_tracks() noexcept;

/// @brief [audio] [interaction] The table of @p song a reader reads: on the render, the published one, taken with the
///        batch of its last change; off it, the newest (newest_tracks()).
/// @param song The song the caller reads.
/// @return The table, or nullptr.
[[nodiscard]] const TrackTable* tracks_table_of(const ::Song& song) noexcept;

/// @brief [interaction] Whether the published table names @p drum among a kit's rows.
[[nodiscard]] bool published_tracks_name(const Drum* drum) noexcept;

/// @brief [audio] The drums @p kit's rows play, in the records' order, a row whose drum is not built skipped: the
///        published table's when it is @p song's. With none for the kit the render plays no rows, counted on host.
/// @param song The song @p kit is in.
/// @param kit  The kit.
/// @return The rows' drums; empty when the table does not hold the kit.
[[nodiscard]] std::span<Drum* const> published_rows(const ::Song& song, const ::Kit& kit) noexcept;

/// @brief [interaction] Retires the table a swap moved out, if any.
/// @throws The allocator's exception when there is no room on the retire list.
void retire_swapped_out_tracks();

#ifdef DELUGE_HOST
/// @brief Render reads of a kit the published table did not hold.
[[nodiscard]] uint32_t kit_rows_missing() noexcept;
/// @brief Whether a table waits in the incoming slot.
[[nodiscard]] bool incoming_tracks_held() noexcept;
/// @brief Whether a table a swap moved out waits for the interaction tier to retire it.
[[nodiscard]] bool swapped_out_tracks_held() noexcept;
/// @brief Outermost record operations that ended on the render: each noted a change for the next pass.
[[nodiscard]] uint32_t render_operation_ends() noexcept;
/// @brief Tables swapped straight into the published slot on the interaction tier (not taken with a batch).
[[nodiscard]] uint32_t tracks_direct_swaps() noexcept;
/// @brief Record operations off the render that took the render's hold (RenderHold::Whole, with nothing holding it
///        before them): an unheld operation's own end adds none, a held one inside it adds one.
[[nodiscard]] uint32_t held_record_operations() noexcept;
#endif

/// Whether a record operation holds the render off while it lives.
enum class RenderHold : uint8_t {
	Whole, ///< held from its start to its end's publish: a write the render could meet half made
	None,  ///< held by nothing of its own: a write the render meets only as published (a kit clip's row list, its
	       ///< rows' records), whose engine writes hold narrowly; inside a held operation or section it is held
};

/// @brief [audio] [interaction] The drums @p kit's rows play, in the records' order: on the render tier
///        published_rows(); on the interaction tier the published table's when it is @p song's and its rows are the
///        whole kit, else the kit's own rows and pool (Kit::drums()).
/// @param scratch Where the kit's drums are gathered when the table does not hold the kit.
[[nodiscard]] std::span<Drum* const> kit_rows_of(const ::Song& song, const ::Kit& kit, std::vector<Drum*>& scratch);

/// @brief [interaction] Builds @p song's table into the incoming slot, for the swap that makes it current.
/// @param song A song a swap is about to make current.
/// @return Whether it was built.
/// @throws The allocator's exception when there is no room.
bool publish_incoming_tracks(::Song& song);

/// @brief [interaction] Retires the incoming table: its song will not be swapped in.
void discard_incoming_tracks();

/// @brief [audio] [interaction] At a swap making @p song current: moves its incoming table into the slot; the one it
///        replaces is retired by the interaction tier's next publish.
/// @param song The song now current.
void promote_incoming_tracks(const ::Song& song) noexcept;

/// @brief [interaction] A write to the records: holds the render off while it lives (RenderHold::Whole; a write the
///        render meets only as published opens RenderHold::None and holds nothing of its own) and, when the
///        outermost one ends, publishes the table before the render resumes, so the render never reads instances the
///        store no longer holds. Nested operations publish once, at the outermost end; a write to a song that is not
///        current (a load) publishes nothing; at the outermost end each kit's drums are reconciled to its rows first
///        (model/instrument/kit_reconciler.h). An operation spans the write only: never a clip's or output's deletion,
///        whose retire may wait on the render. The outermost operation off the render is timed as a `record-op` span
///        (playback::MaskedSpan, ALPHA builds and the host), on the host under the source line that opened it.
class RecordOperation {
public:
	// The site is the caller's file and line (__builtin_FILE and __builtin_LINE, not std::source_location, whose
	// per-site record also keeps the enclosing function's name), taken on the host only: the device image's SRAM
	// spares neither the file names nor the arguments at every site, so it times its operations under the one name.
#ifdef DELUGE_HOST
	/// @brief Begins a write to @p song's instances.
	/// @param song The song whose instances change.
	/// @param file The file that opens it, its span's site.
	/// @param line The line that opens it.
	explicit RecordOperation(::Song& song, const char* file = __builtin_FILE(), uint32_t line = __builtin_LINE())
	    : RecordOperation{&song, RenderHold::Whole, file, line} {}
	/// @brief Begins a write to @p song's instances, holding the render as @p hold says.
	/// @param song The song whose instances change.
	/// @param hold Whether it holds the render off.
	/// @param file The file that opens it, its span's site.
	/// @param line The line that opens it.
	RecordOperation(::Song& song, RenderHold hold, const char* file = __builtin_FILE(),
	                uint32_t line = __builtin_LINE())
	    : RecordOperation{&song, hold, file, line} {}
	/// @brief Begins a write to @p song's instances; with no song (none current) it only holds the render off.
	/// @param song The song whose instances change, or nullptr.
	/// @param file The file that opens it, its span's site.
	/// @param line The line that opens it.
	explicit RecordOperation(::Song* song, const char* file = __builtin_FILE(), uint32_t line = __builtin_LINE())
	    : RecordOperation{song, RenderHold::Whole, file, line} {}
	/// @brief Begins a write to @p song's instances, holding the render as @p hold says; with no song it only holds
	///        the render off, if @p hold says so.
	/// @param song The song whose instances change, or nullptr.
	/// @param hold Whether it holds the render off.
	/// @param file The file that opens it, its span's site.
	/// @param line The line that opens it.
	RecordOperation(::Song* song, RenderHold hold, const char* file = __builtin_FILE(),
	                uint32_t line = __builtin_LINE());
#else
	/// @brief Begins a write to @p song's instances.
	/// @param song The song whose instances change.
	explicit RecordOperation(::Song& song) : RecordOperation{&song, RenderHold::Whole} {}
	/// @brief Begins a write to @p song's instances, holding the render as @p hold says.
	/// @param song The song whose instances change.
	/// @param hold Whether it holds the render off.
	RecordOperation(::Song& song, RenderHold hold) : RecordOperation{&song, hold} {}
	/// @brief Begins a write to @p song's instances; with no song (none current) it only holds the render off.
	/// @param song The song whose instances change, or nullptr.
	explicit RecordOperation(::Song* song) : RecordOperation{song, RenderHold::Whole} {}
	/// @brief Begins a write to @p song's instances, holding the render as @p hold says; with no song it only holds
	///        the render off, if @p hold says so.
	/// @param song The song whose instances change, or nullptr.
	/// @param hold Whether it holds the render off.
	RecordOperation(::Song* song, RenderHold hold);
#endif
	~RecordOperation();
	RecordOperation(const RecordOperation&) = delete;
	RecordOperation& operator=(const RecordOperation&) = delete;
	RecordOperation(RecordOperation&&) = delete;
	RecordOperation& operator=(RecordOperation&&) = delete;

private:
	/// Enters the operation; times it when it is the outermost held one off the render.
	void begin(RenderHold hold);

	/// The render held off for a RenderHold::Whole operation, released after the destructor's body has published.
	std::optional<AudioExcludedSection> section_;
	::Song* song_;
#ifdef DELUGE_HOST
	const char* file_; ///< The site the operation is timed under
	uint32_t line_;
#endif
#if ALPHA_OR_BETA_VERSION || defined(DELUGE_HOST)
	uint64_t startUs_{0};
	bool timed_{false}; ///< Whether this is the outermost held operation off the render, timed from startUs_
#endif
};

#ifdef DELUGE_HOST
/// What the instance shadow has seen.
struct TrackShadowCounts {
	uint32_t agreed;     ///< Checks whose table matched the store.
	uint32_t mismatches; ///< Checks whose table differed: a write that did not publish.
	uint32_t publishes;  ///< Tables published.
};

/// @brief [audio] [interaction] Whether the published table holds @p song's records: each output's track equal to its
///        instances and a kit's rows, an output the table has no track for holding none, and every kit clip row playing
///        the drum its link names. Never follows a pointer from the table: a clip is compared with the one its record
///        names, a drum with the kit's own.
/// @param song The current song.
/// @return True when they agree, or when no table is the song's.
[[nodiscard]] bool track_table_agrees(const ::Song& song) noexcept;

/// @brief [audio] [interaction] Counts whether the published table agrees with @p song's instance store (none
///        inside an RecordOperation). The render checks at every block start; the interaction tier at every job's
///        end, before the job-end refresh republishes and would hide a write that did not publish.
/// @param song The current song.
void check_track_shadow(const ::Song& song) noexcept;

/// @return The shadow's counts so far.
[[nodiscard]] TrackShadowCounts track_shadow_counts() noexcept;
#endif

} // namespace deluge::model
