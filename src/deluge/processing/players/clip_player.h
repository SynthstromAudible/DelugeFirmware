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
#include "processing/players/binding.h"
#include "processing/players/lane_engine.h"
#include "processing/players/played_set.h"
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

class Instrument;
class InstrumentClip;
class NoteRow;

namespace deluge::players {

class ClipPlayer;

/// @brief What a clip player's block plays and how it reacts, as data: its set kind, the keys of its slots for a
///        collection, its reaction to a change it plays (the clip's or row's receiver, a CC send, ...), and whether a
///        bind or seek reports what it changes (the CCs do: a launch sends each that differs, as their notify did).
struct BlockKind {
	SetKind kind;
	std::span<const int32_t> (*keys)(const ParamCollection& collection);
	void (*react)(ClipPlayer& player, NoteRow* row, int32_t key, int32_t old_value, int32_t new_value);
	bool reports_seek;
};

/// The clip's own expression set (mono expression) and a row's (per-note expression).
extern const BlockKind kMonoExpression;
extern const BlockKind kRowExpression;

/// @brief What an instrument's active clip plays of its expression: the clip's own set (mono expression, a melodic
///        clip's) and each note row's (per-note expression: a melodic row's, a kit's sound-drum row's), each on its own
///        schedule, since a row may play from its own position. The instrument holds it; a set's player reacts to its
///        changes as the set's manager did (the clip's or row's receiver: its instrument, or the row's drum).
class ClipPlayer final : public Binding {
public:
	explicit ClipPlayer(Instrument& owner) : owner_(owner) {}
	ClipPlayer(const ClipPlayer&) = delete;
	ClipPlayer& operator=(const ClipPlayer&) = delete;
	~ClipPlayer();

	/// @brief [interaction, the render held off] Room for @p rows rows (grown, never shrunk): a bind on the render
	///        plays only the rows it has room for.
	/// @return Whether room was made.
	bool reserve_rows(int32_t rows);
	[[nodiscard]] int32_t row_capacity() const { return static_cast<int32_t>(rows_.size()); }
	/// @brief [either tier] Play @p clip's expression (its mono set and its rows' sets that have one, within room);
	///        @p clip null: play none.
	void bind(InstrumentClip* clip);
	void unbind();
	/// @brief Whether it plays @p clip and every row of it that it should, each from that row.
	[[nodiscard]] bool plays(const InstrumentClip& clip) const;
	/// @brief The value lane @p dimension of @p row plays now, where this player plays the row.
	[[nodiscard]] std::optional<int32_t> row_value(const NoteRow& row, int32_t dimension) const;
	/// @brief [render] Move each interpolating slot of every set on by @p samples.
	void tick_samples(int32_t samples);
	/// @brief [render] Take what was published since: each set at its row's position.
	void follow();
	/// @brief Host test instrumentation: each bound set's manager cursors read the sentinel (see PlayedSetCore).
	void poison() const;
	[[nodiscard]] InstrumentClip* clip() const { return clip_; }
	/// @brief The row the set played from @p collection reacts for (null: the clip's own set, or not played here).
	[[nodiscard]] const NoteRow* row_of(const ParamCollection& collection) const;
	/// @brief Whether the set played from @p collection has followed every publish of it.
	[[nodiscard]] bool current(const ParamCollection& collection) const;

	// Binding: a call names the collection it concerns, one of the sets played here.
	void sourceGone(const ParamCollection& collection) override;
	std::optional<int32_t> advance(const Advance& advance) override;
	std::optional<int32_t> advance_set(const ParamCollection& collection, const Advance& advance) override;
	[[nodiscard]] bool has_automation() override;
	void schedule_now(const ParamCollection& collection) override;
	void pingponged(const ParamCollection& collection) override;
	void schedule_all_now() override;
	void sought(const ParamCollection& collection, int32_t key, const project::lane_play::Context& where) override;
	void grabbed(const ParamCollection& collection, int32_t key, int32_t pos, int32_t length) override;
	[[nodiscard]] std::optional<int32_t> played(const ParamCollection& collection, int32_t key) const override;
	[[nodiscard]] bool overriding(const ParamCollection& collection, int32_t key) const override;
	void apply(const PlayerCommand& command) override;

private:
	/// One set played on its own schedule, reacting for its row (null: the clip's own set) as its kind says.
	struct Block : ChangeSink {
		ClipPlayer* owner{};
		const BlockKind* kind{};
		NoteRow* row{}; ///< refreshed from the set after an announced change (repoint): rows move
		bool is_row{};  ///< a row's set (row null then means the row is gone: it reacts to nothing)
		LaneEngine engine;
		virtual PlayedSetCore& set() = 0;
		[[nodiscard]] const PlayedSetCore& set() const { return const_cast<Block*>(this)->set(); }
		void changed(SetKind kind, int32_t key, int32_t old_value, int32_t new_value) override;

	protected:
		~Block() = default;
	};
	/// A block whose set has room for @p N slots.
	template <std::size_t N>
	struct SizedBlock final : Block {
		PlayedSet<N> storage;
		using Block::set;
		PlayedSetCore& set() override { return storage; }
	};
	/// A row's block: room for the most slots a row's kinds key.
	using RowBlock = SizedBlock<kNumExpressionDimensions>;

	void bind_block(Block& block, const BlockKind& kind, ParamCollection& collection, NoteRow* row);
	/// Point each row block at the row holding its set, if a change was announced since it last looked: a row inserted,
	/// deleted or moved moves the rows after it, and a reaction (on either tier) must not reach a moved row's
	/// neighbour.
	void repoint();
	[[nodiscard]] Block* block_of(const ParamCollection& collection);
	[[nodiscard]] const Block* block_of(const ParamCollection& collection) const;
	template <class Fn>
	void for_each_bound(Fn fn);

	Instrument& owner_;
	InstrumentClip* clip_{};
	SizedBlock<kNumExpressionDimensions> mono_;
	std::vector<std::unique_ptr<RowBlock>> rows_; ///< room made off the render; the first rows_bound_ are bound
	int32_t rows_bound_{};
	uint32_t pointed_{~0u}; ///< the announcement count the row pointers were last checked at
};

/// @brief Whether a row of @p clip has its expression played by its instrument's expression player: a melodic clip's
///        row, or a kit row whose drum is a sound (a MIDI or gate drum's row stays on its manager until a2b2b2).
[[nodiscard]] bool rowExpressionPlayed(const InstrumentClip& clip, const NoteRow& row);

} // namespace deluge::players
