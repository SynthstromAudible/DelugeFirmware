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

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <span>
#include <vector>

class Drum;
class Kit;

namespace deluge::model {

/// @brief A kit's runtime drums, by id. It holds no order: the kit's rows record is the order. Every write holds the
///        render off (noteDrumListEdit's section, or a RecordOperation), so a render-tier read sees it whole.
class DrumPool {
public:
	/// @brief The drum with id @p id, or nullptr.
	[[nodiscard]] Drum* find(project::KitRowId id) const noexcept;
	/// @brief Hold @p drum under its id. False for a drum with no id, or an id held already.
	bool add(Drum* drum);
	/// @brief Hand back the drum held under @p id; nullptr when none is.
	[[nodiscard]] Drum* take(project::KitRowId id) noexcept;
	/// @brief Hold exactly the drums of @p drums that have ids.
	void assign(std::span<Drum* const> drums);
	/// @brief Every drum held, in id order: for a walk that needs no row order (a retired kit's let-go, teardown).
	[[nodiscard]] std::span<Drum* const> unordered() const noexcept { return drums_; }
	/// @brief How many drums it holds.
	[[nodiscard]] std::size_t size() const noexcept { return drums_.size(); }

private:
	std::vector<Drum*> drums_; ///< Sorted by id: a kit holds at most a few hundred drums.
};

#ifdef DELUGE_HOST
/// @brief [audio] [interaction] Reads of a kit's rows record (Kit::rows_view()) the render tier made: none, since the
///        render's rows are the published table's.
[[nodiscard]] uint32_t render_rows_view_reads() noexcept;
#endif

/// @brief A kit's drums in its rows' order: each row's drum from the pool, a row whose drum is not built skipped. On
/// the
///        interaction tier it reads the kit's rows afresh at every step, so a walk whose steps write the records (a
///        refresh replaces them) goes on by place, as an index walk would. On the render tier it walks the published
///        table's rows, which the render reads instead of the records. It allocates nothing.
class RowDrums {
public:
	/// @brief Forward iterator over the rows' drums.
	class iterator {
	public:
		using iterator_category = std::forward_iterator_tag;
		using value_type = Drum*;
		using difference_type = std::ptrdiff_t;
		using pointer = Drum**;
		using reference = Drum*;
		iterator() = default;
		/// @param kit   The kit.
		/// @param at    The first row to look at, or -1 for the end.
		/// @param table The published table's rows of the kit, which the iterator walks instead of the kit's rows; or
		///              nullptr.
		iterator(const ::Kit* kit, int32_t at, const std::span<Drum* const>* table)
		    : kit_(kit), table_(table), at_(at) {
			skip();
		}
		/// @return The drum of the row it is at.
		[[nodiscard]] Drum* operator*() const;
		iterator& operator++() {
			++at_;
			skip();
			return *this;
		}
		iterator operator++(int) {
			iterator was = *this;
			++*this;
			return was;
		}
		[[nodiscard]] bool operator==(const iterator& other) const {
			return done() ? other.done() : !other.done() && at_ == other.at_;
		}

	private:
		/// @return Whether it is past the kit's rows (or is the end).
		[[nodiscard]] bool done() const;
		/// @brief Move on past rows whose drum is not built, reading the rows once.
		void skip();
		const ::Kit* kit_{nullptr};
		const std::span<Drum* const>* table_{nullptr};
		int32_t at_{-1};
	};

	/// @brief [audio] [interaction] On the render tier, the published table's rows of @p kit (published_rows()); on
	///        the interaction tier, the kit's rows as they stand.
	/// @param kit The kit whose drums to walk.
	explicit RowDrums(const ::Kit& kit);
	[[nodiscard]] iterator begin() const { return {kit_, 0, table_ ? &rows_ : nullptr}; }
	[[nodiscard]] iterator end() const { return {kit_, -1, table_ ? &rows_ : nullptr}; }
	/// @brief Whether no row has a drum.
	[[nodiscard]] bool empty() const { return begin() == end(); }

private:
	const ::Kit* kit_;
	std::span<Drum* const> rows_;
	bool table_{false};
};

} // namespace deluge::model
