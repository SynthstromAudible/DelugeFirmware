/*
 * Copyright © 2027 Synthstrom Audible Limited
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
/// @file
/// @brief A song batch's lanes (model::RowBatch::lanes): the collections whose lanes the jobs since the last batch
/// changed, each with its new snapshot, and the arrangement takes' next repeats. The render takes them with the batch,
/// so a block plays an operation's lanes with its rows, or neither.

import std;

class ParamCollection;

namespace deluge::modulation {

struct LaneSnapshot;

/// @brief The lanes a batch carries. Built on the interaction tier (LanePublication's held part), immutable once the
///        batch is handed over but for take() and a withdrawal made with the render held off.
class LanePublication;

class LaneBatch {
public:
	/// A collection's new snapshot, which the take makes the one it plays.
	struct Lane {
		ParamCollection* collection; ///< null: withdrawn, its collection gone
		LaneSnapshot* snapshot;
	};
	/// A collection's next repeat, which the take makes the one a loop end swaps in.
	struct Repeat {
		ParamCollection* collection; ///< null: withdrawn, its collection gone
		LaneSnapshot* snapshot;      ///< null: the collection's next repeat is dropped (its take no longer records)
		/// The take's TakeRepeats::appended when it was built: a loop end swaps it in only for that repeat.
		std::uint32_t built_for;
	};
	std::vector<Lane> lanes;
	std::vector<Repeat> repeats;

	LaneBatch() = default;
	LaneBatch(const LaneBatch&) = delete;
	LaneBatch& operator=(const LaneBatch&) = delete;
	LaneBatch(LaneBatch&& other) noexcept;
	LaneBatch& operator=(LaneBatch&& other) noexcept;
	/// @brief [interaction] Lets go of what the batch owns: the snapshots it displaced once taken, else its own.
	~LaneBatch();

	[[nodiscard]] bool empty() const noexcept { return lanes.empty() && repeats.empty(); }
	/// @brief [interaction] Makes room for what the take displaces, before the batch is handed over.
	/// @throws std::bad_alloc; nothing changes then.
	void seal();
	/// @brief [render], or [interaction] with the render held off: makes each entry's snapshot its collection's, and
	///        brings each changed collection's player forward to its next event. Const as RowBatch::took is: a batch is
	///        published const (base::concurrency::Publication), and what its take writes is the take's own record.
	void take() const noexcept;
	/// @return Whether the render has finished taking it: until then a withdrawal holds the render off.
	[[nodiscard]] bool taken() const noexcept { return taken_.load(std::memory_order_acquire); }

private:
	friend class LanePublication;
	void release() noexcept;
	/// What the take displaced: each lane's played snapshot, then each repeat's next repeat, in entry order.
	mutable std::vector<LaneSnapshot*> displaced_;
	/// [render] written once the take has finished; [interaction] read, without a hold where no withdrawal follows.
	mutable std::atomic<bool> taken_{false};
	/// [interaction] The next older batch handed over with lanes (LanePublication's waiting list); not moved: a batch
	/// moves only before it is handed over or once it is forgotten.
	LaneBatch* nextWaiting_ = nullptr;
};

} // namespace deluge::modulation
