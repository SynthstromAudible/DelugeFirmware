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

#include "project/topology/ids.h"

import std.compat;

class Drum;
class ParamCollection;

namespace deluge::model {
struct RowParams;
} // namespace deluge::model
class InstrumentClip;

namespace deluge::project {
struct DocNoteRow;
} // namespace deluge::project

namespace deluge::players {

/// @brief One row's play state as the interaction tier observes it (ClipPlayView).
struct RowPlayView {
	project::NoteRowId id{};
	int32_t pos{0};
	int32_t repeat_count{0};
	bool reversed{false};
	bool sounding{false};
};

/// The most rows of a clip its observation carries: a reader of a row past them reads the row's player itself.
inline constexpr std::size_t kObservedRows = 64;

/// @brief A clip's rows' play state, as the render last published it for the interaction tier to read unheld: the
///        first count rows hold it (the render writes only those, in place).
struct ClipPlayView {
	const InstrumentClip* clip{nullptr};
	int32_t rows_ticks_behind{0};
	uint32_t count{0};
	std::array<RowPlayView, kObservedRows> rows{};
};

/// @brief One published row of a clip, as its clip player plays it: the row's record as the render last took it, the
///        kit row's drum, and where the row stands. Keyed by the row's id, so it keeps its state across a reorder of
///        the rows around it.
///
///        Tiers: the render writes the play state, and the identity (id, record, index, drum, expression, params,
///        arp, pending, made_after) at each take; off the render either is written only with the render held, through
///        ClipPlayer::claim() (which counts an unheld one: rowPlayWritesUnheld()) or, for a kit row's drum alone,
///        ClipPlayer::take_drums() (a track table published with the render held), and read only with the render held
///        (ClipPlayer::find() counts an unheld one: rowPlayReadsUnheld()). The play state's fields are relaxed
///        atomics, so the render's own reads never tear across a held write; a reader off the render with the render
///        live reads its clip's observation (row_play_view()).
class RowPlayer {
public:
	project::NoteRowId id{};
	/// The record the render plays the row from (the clip's published table's), set at the take; null for a row made
	/// since the last table the render took.
	const project::DocNoteRow* record{nullptr};
	/// The row's entry in the clip's published table: its place in the table's order.
	std::size_t index{0};
	/// A kit row's drum, as the published track table names it by the row's kit row; null for any other row.
	Drum* drum{nullptr};
	/// A melodic row's expression set, as its table's entry names it (model::ClipRows::Entry::expression): what the
	/// instrument's sets bind the row's block to without the row list. Skipped once gone().
	ParamCollection* expression{nullptr};
	/// The row's params box, as its table's entry names it (model::ClipRows::Entry::params): what a kit row's drum
	/// renders and binds by without the row list.
	model::RowParams* params{nullptr};
	/// A MIDI or gate drum row's arp set, as its table's entry names it (model::ClipRows::Entry::arp).
	ParamCollection* arp{nullptr};
	/// Made off the render for a row no table the render took holds yet: kept at a take until a table built after it
	/// was made leaves it out.
	bool pending{false};
	/// For a pending player: the newest table handed over for its clip when it was made (null: none yet).
	const void* made_after{nullptr};
	/// [render] For a pending player: a seek or step passed it over, so the take that finds it seeks it where the
	/// clip stands (ClipPlayer::reseek_row()).
	bool missed_steps{false};

	/// @brief The row starts afresh as @p row: nothing played yet.
	void reset(project::NoteRowId row) noexcept;
	/// @brief [interaction] Takes @p other's play state, as a clone's row starts where its source's stands. Only for
	///        a player the render cannot reach yet: it counts no write.
	void copy_play_state(const RowPlayer& other) noexcept;

	/// The row's own play position, where it has one (NoteRow::hasIndependentPlayPos()).
	[[nodiscard]] int32_t pos() const noexcept { return load(pos_); }
	void set_pos(int32_t pos) noexcept { store(pos_, pos); }
	[[nodiscard]] int32_t repeat_count() const noexcept { return load(repeat_count_); }
	void set_repeat_count(int32_t count) noexcept { store(repeat_count_, count); }
	[[nodiscard]] bool reversed() const noexcept { return load(reversed_); }
	void set_reversed(bool reversed) noexcept { store(reversed_, reversed); }
	/// Whether the sequencer sounds a note of the row now.
	[[nodiscard]] bool sounding() const noexcept { return load(sounding_); }
	void set_sounding(bool sounding) noexcept { store(sounding_, sounding); }
	/// The forward position before which the row's note-ons are ignored: a note quantized later than it was played
	/// sounds once. 0 for none.
	[[nodiscard]] uint32_t ignore_note_ons_before() const noexcept { return load(ignore_note_ons_before_); }
	void set_ignore_note_ons_before(uint32_t pos) noexcept { store(ignore_note_ons_before_, pos); }
	/// @return The view the interaction tier observes.
	[[nodiscard]] RowPlayView view() const noexcept {
		return {.id = id, .pos = pos(), .repeat_count = repeat_count(), .reversed = reversed(), .sounding = sounding()};
	}

private:
	template <class T>
	[[nodiscard]] static T load(const T& field) noexcept {
		return std::atomic_ref{const_cast<T&>(field)}.load(std::memory_order_relaxed);
	}
	template <class T>
	static void store(T& field, T value) noexcept {
		std::atomic_ref{field}.store(value, std::memory_order_relaxed);
	}

	alignas(std::atomic_ref<int32_t>::required_alignment) int32_t pos_{0};
	alignas(std::atomic_ref<int32_t>::required_alignment) int32_t repeat_count_{0};
	alignas(std::atomic_ref<uint32_t>::required_alignment) uint32_t ignore_note_ons_before_{0};
	alignas(std::atomic_ref<bool>::required_alignment) bool reversed_{false};
	alignas(std::atomic_ref<bool>::required_alignment) bool sounding_{false};
};

/// @return Host builds: the claims of a row player to write off the render with the render not held, since boot.
[[nodiscard]] uint32_t rowPlayWritesUnheld() noexcept;
/// @return Host builds: the finds of a row player off the render with the render not held, for a clip it reaches.
[[nodiscard]] uint32_t rowPlayReadsUnheld() noexcept;
#ifdef DELUGE_HOST
/// Counts a claim to write off the render with the render not held.
void note_unheld_row_play_write() noexcept;
/// Counts a find off the render with the render not held, for a clip the render reaches.
void note_unheld_row_play_read() noexcept;
#endif

} // namespace deluge::players

/// @brief [task] players::rowPlayWritesUnheld(), for the harness: any fails the run.
/// @return The count.
extern "C" uint32_t deluge_row_play_writes_unheld(void);
/// @brief [task] players::rowPlayReadsUnheld(), for the harness: any fails the run.
/// @return The count.
extern "C" uint32_t deluge_row_play_reads_unheld(void);
