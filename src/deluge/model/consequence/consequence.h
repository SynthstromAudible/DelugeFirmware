/*
 * Copyright © 2017-2023 Synthstrom Audible Limited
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
#include "memory/heaps.h"
import std.compat;

class InstrumentClip;
class Song;
class ModelStack;
namespace deluge::project {
struct Baselines;
} // namespace deluge::project

namespace deluge::edits {
class LaneStates;
class RecordStates;
} // namespace deluge::edits

class Consequence {
public:
	enum {
		CLIP_BEGIN_LINEAR_RECORD = 2,
		PARAM_CHANGE = 3,
		CONSEQUENCE_EDIT = 5, ///< A ConsequenceEdit: a ReversibleEdit's inverse
		TEMPO_CHANGE = 6,     ///< A ConsequenceTempoChange
		OVERDUB_BEGUN = 7,    ///< A ConsequenceOverdubBegun: a pending overdub's recording start, by id
	};

	Consequence();
	virtual ~Consequence();

	virtual void prepareForDestruction(int32_t whichQueueActionIn, Song* song) {}
	virtual Error revert(TimeType time, ModelStack* modelStack) = 0;
	/// @brief Puts back, ahead of an undo's records, what of the state before the step the views draw on the way to it:
	///        an undo's navigation starts its transition before the records revert. Nothing by default.
	virtual void revert_early(Song& /*song*/) const {}
	/// @brief What revert() would refuse with in @p song as it stands, changing nothing; Error::NONE where it goes
	/// ahead. A step any of whose records refuses is not undone (or redone), and stays where it is.
	/// @param step_end    The baselines the whole step leaves (ReversibleEdit::end_baselines); null judges by @p
	/// song's.
	/// @param lane_states The ids the step's records judged before this one leave its lanes holding, into which this
	///                    one writes what its own revert leaves; null judges each lane as it stands.
	/// @param record_states The versions the step's records judged before this one leave its owner records holding,
	///                      as lane_states for lanes; null judges each record as it stands.
	[[nodiscard]] virtual Error revert_refusal(Song& /*song*/, const deluge::project::Baselines* /*step_end*/ = nullptr,
	                                           deluge::edits::LaneStates* /*lane_states*/ = nullptr,
	                                           deluge::edits::RecordStates* /*record_states*/ = nullptr) const {
		return Error::NONE;
	}
	/// @return Whether revert_refusal() may refuse; the default never does.
	[[nodiscard]] virtual bool revert_may_refuse() const noexcept { return false; }
	/// @brief Writes into @p into what revert() leaves in its owner's baselines, an owner @p into lacks taken from
	/// @p from first; the default changes none.
	virtual void revert_end_baselines(const deluge::project::Baselines& /*from*/,
	                                  deluge::project::Baselines& /*into*/) const {}
	/// @return Whether revert() frees what another record of the step may need, so it goes before the step's others.
	[[nodiscard]] virtual bool reverts_first() const noexcept { return false; }
	/// @return Whether revert() reads what the step's version pairs put back (a track listed again), so it goes after
	///         the step's others, undo and redo alike.
	[[nodiscard]] virtual bool reverts_last() const noexcept { return false; }
	/// @return The pass Action::revert takes this record in: 0 first, 1 with the step's others, 2 last.
	[[nodiscard]] uint8_t revert_pass() const noexcept { return reverts_first() ? 0 : reverts_last() ? 2 : 1; }
	/// @return The bytes this record holds, itself included, for the undo budget.
	[[nodiscard]] virtual std::size_t memory_bytes() const noexcept = 0;
	/// @brief The file this consequence's revert() will bind, if it binds one.
	///
	/// deluge::model::Reversion asks every consequence this BEFORE reverting and loads what comes back, so revert()
	/// finds the file in memory and reads nothing. A consequence that binds no file returns null, which is almost
	/// all of them.
	/// @return The file path revert() needs bound first, or null if it needs none.
	[[nodiscard]] virtual const std::string* filePathNeededForRevert() const { return nullptr; }
	Consequence* next{};
	uint8_t type;
	/// The pass Action::revert takes this record in (revert_pass()): read for every record before any goes back.
	uint8_t reverts_in_pass{1};
};

/// @brief Frees an undo record made by make_consequence(): destroys it and returns its SDRAM.
struct ConsequenceDelete {
	/// @param consequence The record to free; may be null.
	void operator()(Consequence* consequence) const noexcept;
};

/// @brief An undo record not yet in a step. Action::add_consequence() takes it into the step's list.
using ConsequenceRecord = std::unique_ptr<Consequence, ConsequenceDelete>;

/// @brief Makes an undo record in SDRAM, like every record in a step's list.
/// @return The record, or an empty one when there is no room.
template <std::derived_from<Consequence> T, class... Args>
[[nodiscard]] ConsequenceRecord make_consequence(Args&&... args) {
	static_assert(alignof(T) <= 16, "alloc_sdram aligns to 16");
	void* memory = deluge::memory::alloc_sdram(sizeof(T));
	if (memory == nullptr) {
		return ConsequenceRecord{};
	}
	return ConsequenceRecord{new (memory) T(std::forward<Args>(args)...)};
}
