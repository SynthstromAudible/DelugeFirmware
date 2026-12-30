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

import std.compat;

#include "definitions_cxx.hpp"
#include "processing/players/binding.h"
#include "processing/players/lane_engine.h"
#include "processing/players/played_set.h"
#include "processing/players/row_player.h"
#include "processing/players/set_kind.h"
#include "processing/players/unplayed_reactions.h"
#include "project/lane_play.h"
#include "project/topology/ids.h"

import deluge.base.concurrency.observation;
import deluge.note_devices.arp.params;

class Instrument;
class InstrumentClip;
class NoteRow;

namespace deluge::players {

class ActiveClipSets;
class ClipPlayer;

/// @brief What a clip player's block plays and how it reacts, as data: its set kind, the keys of its slots for a
///        collection, and its reaction to a change it plays (the clip's or row's receiver, a CC send, ...).
struct BlockKind {
	SetKind kind;
	/// The keys of @p collection's slots, written into @p scratch where they are not fixed.
	std::span<const int32_t> (*keys)(const ParamCollection& collection, std::span<int32_t> scratch);
	/// @param row The row the set reacts for: none for the clip's own set.
	void (*react)(ActiveClipSets& player, std::optional<RowTarget> row, int32_t key, int32_t old_value,
	              int32_t new_value);
};

/// The clip's own expression set (mono expression) and a row's (per-note expression).
extern const BlockKind kMonoExpression;
extern const BlockKind kRowExpression;
/// A MIDI clip's CC lanes (keyed by CC number; sent through its instrument) and a MIDI or CV clip's own arp set.
extern const BlockKind kClipCCs;
extern const BlockKind kClipArp;
/// A kit's MIDI or gate drum row's arp set (read each block by the drum's arpeggiator).
extern const BlockKind kRowArp;
/// The most slots a CC block keys: every CC number the clip's lanes may name.
inline constexpr std::size_t kCCSlots = CC_NUMBER_NONE + 1;

/// @brief What an instrument's active clip plays of its expression: the clip's own set (mono expression, a melodic
///        clip's) and each note row's (per-note expression: a melodic row's, a kit's sound-drum row's), each on its own
///        schedule, since a row may play from its own position. The instrument holds it; a set's player reacts to its
///        changes as the set's manager did (the clip's or row's receiver: its instrument, or the row's drum).
///
///        A row block is named by its row's id. For a melodic clip the render plays only as published, the render binds
///        the rows' sets from its row players' table entries and the interaction tier from the model rows, so neither
///        walks the other's row list.
class ActiveClipSets final : public Binding {
public:
	explicit ActiveClipSets(Instrument& owner) : owner_(owner) {}
	ActiveClipSets(const ActiveClipSets&) = delete;
	ActiveClipSets& operator=(const ActiveClipSets&) = delete;
	~ActiveClipSets();

	/// @brief [interaction, the render held off] Room for @p rows rows (grown, never shrunk): a bind on the render
	///        plays only the rows it has room for.
	/// @return Whether room was made: false where there was room already, or no memory for more.
	bool reserve_rows(int32_t rows) noexcept;
	[[nodiscard]] int32_t row_capacity() const { return static_cast<int32_t>(rows_.size()); }
	/// How many row blocks are bound now.
	[[nodiscard]] int32_t rows_bound() const { return rows_bound_; }
	/// @brief [either tier] Play @p clip's expression (its mono set and its rows' sets that have one, within room);
	///        @p clip null: play none.
	void bind(InstrumentClip* clip);
	void unbind();
	/// @brief Whether it plays @p clip and every row of it that it should, each from that row.
	[[nodiscard]] bool plays(const InstrumentClip& clip) const;
	/// @brief The value lane @p dimension of @p row plays now, where this player plays the row.
	[[nodiscard]] std::optional<int32_t> row_value(const NoteRow& row, int32_t dimension) const;
	/// @brief [render] Move each interpolating slot of every set on by @p samples, but a MIDI or gate drum row's, which
	///        steps by ticks.
	void tick_samples(int32_t samples);
	/// @brief [render] Take what was published since: each set at its row's position.
	void follow();
	/// @brief [render] Where it plays @p clip: each row block seeks every automated lane to where its row now plays,
	///        as a seek of the rows' managers does (InstrumentClip::setPos), for a list the render does not walk.
	void seek_rows_of(const InstrumentClip& clip);
	[[nodiscard]] InstrumentClip* clip() const { return clip_; }
	/// The values the clip's own arp set plays (a MIDI or CV clip's), where this player plays it.
	[[nodiscard]] std::optional<note_devices::arp::params::Values> arp_values() const;
	/// @brief The values @p row's arp set plays (a kit's MIDI or gate drum row's), where this player plays it.
	[[nodiscard]] std::optional<note_devices::arp::params::Values> row_arp_values(const NoteRow& row) const;
	/// @return As row_arp_values(const NoteRow&), for the row a block names by its id (a list the render does not
	///         walk).
	[[nodiscard]] std::optional<note_devices::arp::params::Values> row_arp_values(project::NoteRowId id) const;
	/// @brief [interaction] The row the set played from @p collection reacts for (null: the clip's own set, or not
	/// played
	///        here).
	[[nodiscard]] const NoteRow* row_of(const ParamCollection& collection) const;
	/// @brief [render] Whether a set of @p row's (null: the clip's own) has an automated lane to step.
	[[nodiscard]] bool has_automation_of(const NoteRow* row);
	/// @brief [render] Play turned round on @p row's sets (null: the clip's own): each turns its interpolations and
	///        steps at the next advance.
	void pingponged_of(const NoteRow* row);
	/// @brief [render] Step @p row's sets (null: the clip's own), each on its own schedule, in the order the owner's
	///        manager lists them.
	/// @return The ticks to the earliest next event among them, if any is automated.
	std::optional<int32_t> advance_of(const NoteRow* row, const Advance& advance);
	/// @brief [render] As has_automation_of(), pingponged_of(), advance_of() and row_value(), for the row @p id: a
	///        melodic row, played from its published record, whose one set (its expression) is found by its id.
	[[nodiscard]] bool has_automation_of_id(project::NoteRowId id);
	void pingponged_of_id(project::NoteRowId id);
	std::optional<int32_t> advance_of_id(project::NoteRowId id, const Advance& advance);
	[[nodiscard]] std::optional<int32_t> row_value_of(project::NoteRowId id, int32_t dimension);
	/// @brief [render], or [interaction] held: publishes @p player's rows' play state for the interaction tier, where
	///        it is the player of the clip this plays (nothing otherwise, or before any room was made).
	void observe(const ClipPlayer& player) noexcept;
	/// @brief [interaction] @p id's play state in @p clip as last observed, where this plays @p clip and the row is
	///        among those observed.
	[[nodiscard]] std::optional<RowPlayView> observed(const InstrumentClip& clip, project::NoteRowId id) noexcept;
	/// @brief [interaction] The ticks @p clip's rows were behind it as last observed, where this plays @p clip.
	[[nodiscard]] std::optional<int32_t> observed_rows_ticks_behind(const InstrumentClip& clip) noexcept;
	/// @brief Whether the set played from @p collection has followed every publish of it.
	[[nodiscard]] bool current(const ParamCollection& collection) const;

	// Binding: a call names the collection it concerns, one of the sets played here.
	void sourceGone(const ParamCollection& collection) override;
	std::optional<int32_t> advance(const Advance& advance) override;
	std::optional<int32_t> advance_set(const ParamCollection& collection, const Advance& advance) override;
	[[nodiscard]] bool schedules_per_set() const override { return true; }
	void keys_changed(const ParamCollection& collection) override;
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
		ActiveClipSets* owner{};
		const BlockKind* kind{};
		NoteRow* row{}; ///< refreshed from the set after an announced change (repoint): rows move
		/// The id of the row the set is in (none for the clip's own set, or a row gone or bound to no record): what a
		/// row played from its published record finds its sets by.
		std::optional<project::NoteRowId> row_id;
		bool is_row{}; ///< a row's set (row null then means the row is gone: it reacts to nothing)
		bool seen{};   ///< a rebind found its set still played
		/// The set is in @p to (null: the clip's own, or gone).
		void point(NoteRow* to);
		/// The set is the row @p id's, played from its published record (a list the render does not walk).
		void point_id(project::NoteRowId id);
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
	using RowBlock =
	    SizedBlock<std::max<std::size_t>(kNumExpressionDimensions, note_devices::arp::params::kParamCount)>;

	void bind_block(Block& block, const BlockKind& kind, ParamCollection& collection, NoteRow* row,
	                std::optional<project::NoteRowId> id);
	/// @return Whether the clip's row list is one the render walks (NoteRowVector::render_walks()): its row blocks name
	///         their rows; otherwise each names its row player's id.
	[[nodiscard]] bool walks() const noexcept;
	/// @return Where the set of @p row (or, null, of the row player @p id) plays from now.
	[[nodiscard]] Position position_of(NoteRow* row, std::optional<project::NoteRowId> id) const;
	/// @return Whether @p block's row is a MIDI or gate drum's, which steps by ticks (its model row's drum, or its row
	///        player's where the block names its row by id).
	[[nodiscard]] bool steps_by_ticks(const Block& block) const;
	/// Point each row block at the row holding its set, if a change was announced since it last looked: a row inserted,
	/// deleted or moved moves the rows after it, and a reaction (on either tier) must not reach a moved row's
	/// neighbour.
	void repoint();
	[[nodiscard]] Block* block_of(const ParamCollection& collection);
	[[nodiscard]] const Block* block_of(const ParamCollection& collection) const;
	template <class Fn>
	void for_each_bound(Fn fn);
	/// Each bound block of @p row (null: the clip's own, CCs, then mono expression, then arp: the manager's order).
	template <class Fn>
	void for_each_of(const NoteRow* row, Fn fn);
	/// The bound block of the melodic row @p id, if any.
	[[nodiscard]] Block* block_of_id(project::NoteRowId id);

	Instrument& owner_;
	InstrumentClip* clip_{};
	SizedBlock<kNumExpressionDimensions> mono_;
	SizedBlock<kCCSlots> ccs_;
	SizedBlock<note_devices::arp::params::kParamCount> clip_arp_;
	/// Bind @p block to @p set as @p kind (a clip-level block): a new set binds afresh; the same set with other keys
	/// (a lane made or gone) is re-keyed, each kept slot keeping where it stands.
	void bind_clip_block(Block& block, const BlockKind& kind, ParamCollection* set);
	/// @brief Re-key @p block, bound to @p set, where its lanes changed, each kept slot where it stands. Apart from
	///        bind_clip_block so its CC-sized scratch is on the stack only when a re-key may be due.
	[[gnu::noinline]] void rekey_clip_block(Block& block, const BlockKind& kind, ParamCollection& set);
	std::vector<std::unique_ptr<RowBlock>> rows_; ///< room made off the render; the first rows_bound_ are bound
	int32_t rows_bound_{};
	uint32_t pointed_{~0u}; ///< the announcement count the row pointers were last checked at
	/// Where the last row's blocks began (for_each_of's scan starts there): a hint, read and written on either tier.
	std::atomic<int32_t> row_hint_{0};
	/// The bound clip's rows' play state for the interaction tier: made in SDRAM with the first row room.
	base::concurrency::Observation<ClipPlayView>* observation_{nullptr};
};

/// @brief The row room an instrument of @p type needs for @p rows rows: a kit's row may give two sets (a MIDI or gate
///        drum's arp and expression), any other row one; none for an output with no clip player.
[[nodiscard]] constexpr int32_t rowRoomFor(OutputType type, int32_t rows) {
	switch (type) {
	case OutputType::KIT:
		return 2 * rows;
	case OutputType::SYNTH:
	case OutputType::MIDI_OUT:
	case OutputType::CV:
		return rows;
	default:
		return 0;
	}
}

/// @brief Whether a row of @p clip has its expression played by its instrument's clip player: a melodic clip's row,
///        or a kit row with a drum.
[[nodiscard]] bool rowExpressionPlayed(const InstrumentClip& clip, const NoteRow& row);

} // namespace deluge::players
