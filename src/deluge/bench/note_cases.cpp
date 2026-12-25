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

/// @file
/// @brief The long-row note cases: what the render's walk of a 2,000-note row and one insert and erase in its middle
/// cost. Written over the engine's NoteVector, whichever container it names, so one source times both.

#include "bench/cases.h"
#include "memory/heaps.h"
#include "model/note/note.h"
#include "model/note/note_vector.h"

import std.compat;

namespace deluge::bench {
namespace {

/// How many notes the long row holds.
constexpr int32_t kLongRowNotes = 2000;
/// The ticks from one note's start to the next's.
constexpr int32_t kLongRowSpacing = 12;
/// The row's loop: one spacing per note.
constexpr int32_t kLongRowLoop = kLongRowNotes * kLongRowSpacing;
/// Where the insert case's note goes: between two notes in the middle of the row.
constexpr int32_t kMiddleKey = kLongRowLoop / 2 + kLongRowSpacing / 2;

/// The index of the first note at or after @p key.
template <typename V>
int32_t first_at_or_after(const V& notes, int32_t key) {
	if constexpr (requires { notes.first_at_or_after(key); }) {
		return notes.first_at_or_after(key);
	}
	else {
		return notes.firstAtOrAfter(key);
	}
}

/// A note inserted at @p key: its index, or none for no memory.
template <typename V>
std::optional<int32_t> insert_sorted(V& notes, int32_t key) {
	if constexpr (requires { notes.insert_sorted(key); }) {
		const auto i = notes.insert_sorted(key);
		return i ? std::optional{*i} : std::nullopt;
	}
	else {
		const auto i = notes.insertSorted(key);
		return i ? std::optional{*i} : std::nullopt;
	}
}

/// The note at @p key erased.
template <typename V>
void delete_at_key(V& notes, int32_t key) {
	if constexpr (requires { notes.delete_at_key(key); }) {
		notes.delete_at_key(key);
	}
	else {
		notes.deleteAtKey(key);
	}
}

/// The long row, made once and kept between cases.
NoteVector& long_row() {
	static auto* row = new (deluge::memory::alloc_fast(sizeof(NoteVector), alignof(NoteVector))) NoteVector{};
	return *row;
}

} // namespace

void LongRowCase::setup(std::size_t /*n*/) {
	NoteVector& row = long_row();
	if (!row.empty()) {
		return;
	}
	for (int32_t n = 0; n < kLongRowNotes; ++n) {
		if (const std::optional<int32_t> i = insert_sorted(row, n * kLongRowSpacing)) {
			row[static_cast<std::size_t>(*i)].length = kLongRowSpacing / 2;
			row[static_cast<std::size_t>(*i)].velocity = 64;
		}
	}
}

void LongRowCase::block(std::size_t /*n*/) {
	NoteVector& row = long_row();
	switch (kind_) {
	case LongRow::Walk: {
		// What the render does at each note it reaches: find the next note from the play position, read it, through
		// the const view the render reads
		const NoteVector& played = row;
		int32_t sum = 0;
		for (int32_t pos = 0; pos < kLongRowLoop; pos += kLongRowSpacing) {
			const int32_t i = first_at_or_after(played, pos);
			const Note& note = played[static_cast<std::size_t>(i)];
			sum += note.length + note.velocity;
		}
		sink_ += sum;
		break;
	}
	case LongRow::InsertErase:
		if (const std::optional<int32_t> i = insert_sorted(row, kMiddleKey)) {
			row[static_cast<std::size_t>(*i)].length = 1;
			delete_at_key(row, kMiddleKey);
		}
		break;
	}
}

} // namespace deluge::bench
