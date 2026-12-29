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

module;

#include "project/capture_stores.h"
#include "project/captured_versions.h"
#include "project/recorder.h"
#include "project/shared.h"

/// @file
/// @brief One write's record changes: each record's first "before", noted by the stores a write goes through, and its
/// "after" as the model holds it. A write is given the transaction (or kUnrecorded) by its caller; nothing global
/// holds it, so a tier that has none (the render) cannot record.
export module deluge.project.transaction;

import std.compat;

export namespace deluge::project {

/// @brief The record versions one write replaced, noted through the sinks it hands the stores (sink(), or a Recorder
///        made from it). It is bound to one model: a write to any other (a trial copy) is noted nowhere. It is neither
///        copied nor moved, as its sinks point at it.
class Transaction {
public:
	explicit Transaction(Song& model);
	~Transaction() = default;
	Transaction(const Transaction&) = delete;
	Transaction& operator=(const Transaction&) = delete;
	Transaction(Transaction&&) = delete;
	Transaction& operator=(Transaction&&) = delete;

	/// @return The model the transaction notes the writes of.
	[[nodiscard]] Song& model() const noexcept { return model_; }

	/// @return Whether pairs() would hold none.
	[[nodiscard]] bool empty() const;

	/// @return Each record noted, with the version it held first and the version the model holds now. A record that
	///         holds what it held first, or a copy of it (same_record()), is left out: a step holding it would undo
	///         nothing.
	[[nodiscard]] CapturedVersions pairs() const;

	/// @return pairs(); the transaction then notes afresh, each record's next "before" the version it holds now.
	[[nodiscard]] CapturedVersions take();

	/// @return The sink a write of store @p S notes into this transaction through. It keeps a record's first version
	///         and asks for no other (`wants`, where the store asks first).
	template <capture_store S>
	[[nodiscard]] S::Noted sink() const noexcept {
		return std::get<capture_detail::IndexOf<S, CapturedStores>::value>(sinks_);
	}

	/// @return A recorder that notes each write to model() into this transaction.
	operator Recorder() const noexcept { // NOLINT(*-explicit-constructor): a writer takes the transaction itself
		return Recorder{sinks_, model_};
	}

private:
	/// @brief Notes @p key's @p before, unless the transaction already holds a version of @p key.
	template <class S>
	static void note(const S::Key& key, const Shared<typename S::Record>& before, void* transaction) {
		PairsOf<S>& pairs = static_cast<Transaction*>(transaction)->noted_.template of<S>();
		if (std::ranges::any_of(pairs, [&](const auto& pair) { return pair.key == key; })) {
			return;
		}
		pairs.push_back({.key = key, .before = before, .after = {}});
	}
	/// @return Whether note() would keep @p key: the transaction holds no version of it yet.
	template <class S>
	static bool wants(const S::Key& key, void* transaction) {
		const PairsOf<S>& pairs = static_cast<const Transaction*>(transaction)->noted_.template of<S>();
		return std::ranges::none_of(pairs, [&](const auto& pair) { return pair.key == key; });
	}
	/// @return The sink of each captured store, each pointing at this transaction.
	[[nodiscard]] Sinks make_sinks() noexcept;

	Song& model_;
	CapturedVersions noted_;
	Sinks sinks_;
};

} // namespace deluge::project
