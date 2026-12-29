#pragma once

/// @file
/// @brief The interaction tier's open transaction, where the engine's writers find it: a slot an edit's step fills
///        for its life (RecordInto), and the scopes that keep some stores' writes out of it (Shield, RecordNothing).
///        The render tier has no slot, so its writes are noted nowhere. A writer asks recorder() or sink() for what
///        to note into; src/project's writers take that explicitly. The slot goes when the engine's writers are
///        handed their transaction by their callers.

#include "project/capture_stores.h"
#include "project/recorder.h"

import std.compat;
import deluge.project.transaction;

namespace deluge::project {
class Song;
} // namespace deluge::project

namespace deluge::edits {

namespace recording_detail {

/// @brief What the interaction tier's slot holds.
struct Slot {
	project::Transaction* transaction{nullptr}; ///< the innermost RecordInto's
	const project::Song* model{nullptr};        ///< the model the slot's scopes are on
	project::StoreSet quiet{};                  ///< the stores whose writes note nowhere, unheld by none
	int frames{0};                              ///< how many RecordInto and RecordNothing scopes are open
};

/// @return The interaction tier's slot.
[[nodiscard]] Slot& slot() noexcept;

/// @brief A scope over the slot: it changes the slot for its life and puts back what it held after. On the render
///        tier it changes nothing.
class SlotScope {
public:
	SlotScope(const SlotScope&) = delete;
	SlotScope& operator=(const SlotScope&) = delete;
	SlotScope(SlotScope&&) = delete;
	SlotScope& operator=(SlotScope&&) = delete;

protected:
	SlotScope() noexcept;
	~SlotScope();
	/// @return The slot to change, or nullptr on the render tier.
	[[nodiscard]] Slot* slot() const noexcept { return slot_; }
	/// @return What the slot held when the scope opened.
	[[nodiscard]] const Slot& outer() const noexcept { return outer_; }

private:
	Slot* slot_;
	Slot outer_{};
};

} // namespace recording_detail

/// @brief For its life, the interaction tier's writes are noted into @p transaction: those of a recorded write
///        (LaneWrite::Edit or LaneWrite::RecordingCommit) to its model. Opened while another is open, it must be over
///        the same transaction (a nested apply passes its outer one on); a frame that keeps its own versions inside
///        another opens nested().
class RecordInto : recording_detail::SlotScope {
public:
	explicit RecordInto(project::Transaction& transaction);
	/// @brief A RecordInto inside another one over a transaction of its own: the outer one's is the slot's again when
	///        it ends.
	[[nodiscard]] static RecordInto nested(project::Transaction& transaction) {
		return RecordInto{transaction, Nested{}};
	}
	~RecordInto() = default;
	RecordInto(const RecordInto&) = delete;
	RecordInto& operator=(const RecordInto&) = delete;
	RecordInto(RecordInto&&) = delete;
	RecordInto& operator=(RecordInto&&) = delete;

private:
	struct Nested {};
	RecordInto(project::Transaction& transaction, Nested /*nested*/);
};

/// @brief For its life, the writes of stores @p S to @p model note nowhere and count as no unheld edit: an edit whose
///        own records undo those writes, or that keeps them past its undo, writes them under one while its other
///        records stay in its step.
template <project::capture_store... S>
class Shield : recording_detail::SlotScope {
public:
	explicit Shield(const project::Song& model) noexcept { shield(model, project::StoreSet::of<S...>()); }
	~Shield() = default;
	Shield(const Shield&) = delete;
	Shield& operator=(const Shield&) = delete;
	Shield(Shield&&) = delete;
	Shield& operator=(Shield&&) = delete;

private:
	void shield(const project::Song& model, project::StoreSet stores) noexcept {
		if (recording_detail::Slot* held = slot()) {
			held->model = &model;
			held->quiet = held->quiet | stores;
		}
	}
};

/// @brief The param managers, shielded for an edit whose own records undo what it writes of them: an Edit's
///        consequences and lane records, which predate the managers' versions (store pairs come only from versioned
///        edits).
using ParamStoresShield = Shield<project::ClipParamRecords, project::BackedParamRecords>;

/// @brief For its life, every store's writes to @p model note nowhere and count as no unheld edit: what it writes is
///        undone by records of its own (a take's), or kept past every undo.
class RecordNothing : recording_detail::SlotScope {
public:
	explicit RecordNothing(const project::Song& model) noexcept;
	~RecordNothing() = default;
	RecordNothing(const RecordNothing&) = delete;
	RecordNothing& operator=(const RecordNothing&) = delete;
	RecordNothing(RecordNothing&&) = delete;
	RecordNothing& operator=(RecordNothing&&) = delete;
};

/// @brief For its life, the writes of stores @p S are noted into the slot's transaction past the shields and the
///        RecordNothing scopes open inside its RecordInto: a write that records itself (a structure write) inside an
///        edit that shields those stores as its own to record.
template <project::capture_store... S>
class PastShields : recording_detail::SlotScope {
public:
	PastShields() noexcept {
		if (recording_detail::Slot* held = slot()) {
			held->quiet = held->quiet.without(project::StoreSet::of<S...>());
		}
	}
	~PastShields() = default;
	PastShields(const PastShields&) = delete;
	PastShields& operator=(const PastShields&) = delete;
	PastShields(PastShields&&) = delete;
	PastShields& operator=(PastShields&&) = delete;
};

/// @return What a write made now notes into: the slot's transaction, its shielded stores quieted, under a recorded
///         write; every store quieted outside one while a transaction is open; nothing on the render tier, or where
///         no scope is open.
[[nodiscard]] project::Recorder recorder() noexcept;

/// @return What a write of store @p S to @p model made now notes into (recorder()).
template <project::capture_store S>
[[nodiscard]] S::Noted sink(const project::Song& model) noexcept {
	return recorder().sink<S>(model);
}

/// @return The slot's transaction, its shields ignored: none outside a recorded write, or on the render tier.
[[nodiscard]] project::Transaction* recording_past_shields() noexcept;

/// @return The slot's transaction for store @p S's writes: none where it is shielded, outside a recorded write, or
///         on the render tier.
template <project::capture_store S>
[[nodiscard]] project::Transaction* recording() noexcept {
	project::Transaction* const transaction = recording_past_shields();
	return transaction != nullptr && !recording_detail::slot().quiet.contains<S>() ? transaction : nullptr;
}

/// @return Whether a RecordInto or RecordNothing is open on the interaction tier: a write made now is noted by its
///         step, or kept from one.
[[nodiscard]] bool recording_open() noexcept;

} // namespace deluge::edits
