#pragma once

#include "base/error.h"

import deluge.project.transaction;

class Action;
class Song;
namespace deluge::project {
class Song;
struct Baselines;
} // namespace deluge::project

namespace deluge::edits {

/// @brief What an Edit executes against.
///
/// `song` is the engine-side controller, needed by Edits that delegate their mutation to engine objects.
class LaneStates;
class RecordStates;

struct Context {
	::Song& song;                 ///< Engine-side song controller.
	deluge::project::Song& model; ///< The authoritative project model.
	/// The undo step the Edit being applied records into (null when none): an Edit driving engine functions passes it
	/// for their automation records.
	Action* step = nullptr;
	/// The baselines an undo step leaves once every record of it has gone back (null outside a step's pre-check): a
	/// record's refusal is judged by them, so a step which freed one route's slot and took another for a third still
	/// goes back, its slot-freeing records first (ReversibleEdit::frees_slots).
	const deluge::project::Baselines* step_end = nullptr;
	/// The node-state ids the step's newer records leave its lanes holding (null outside a step's pre-check): a record
	/// that changes a lane the newer ones change too is judged by the lane as their reverts leave it.
	LaneStates* lane_states = nullptr;
	/// The versions the step's newer records leave its owner records holding (null outside a step's pre-check): a
	/// record pair is judged by the record as their reverts leave it.
	RecordStates* record_states = nullptr;
	/// The transaction the edit's writes are noted into (null where none is open): its step's, an outer apply's for
	/// an edit applied inside another.
	deluge::project::Transaction* transaction = nullptr;
};

/// @brief For its life, @p ctx's transaction is the one given; the one before after.
class InTransaction {
public:
	InTransaction(Context& ctx, deluge::project::Transaction* transaction) noexcept
	    : ctx_{ctx}, outer_{ctx.transaction} {
		ctx.transaction = transaction;
	}
	~InTransaction() { ctx_.transaction = outer_; }
	InTransaction(const InTransaction&) = delete;
	InTransaction& operator=(const InTransaction&) = delete;
	InTransaction(InTransaction&&) = delete;
	InTransaction& operator=(InTransaction&&) = delete;

private:
	Context& ctx_;
	deluge::project::Transaction* outer_;
};

/// @brief A reified forward mutation of persistent state.
///
/// The "Command" of docs/dev/project_model_north_star.md, named Edit to avoid colliding with MIDI/HID command
/// handling. An Edit addresses its target by stable id, resolves at apply time, mutates, and
/// produces the Consequence(s) that invert it into the open Action — the do-site and the
/// undo-record-site are the same object. Edits are UI/off-RT constructs: audio-thread-originated
/// writes (recorded automation) stay on the reconcile path and are NOT Edits.
class Edit {
public:
	virtual ~Edit() = default;

	/// @brief Perform the mutation (and record its undo Consequence(s)).
	///
	/// Any resolved pointer lives only for the duration of this call: an ephemeral borrow, never a stored member.
	///
	/// @param ctx The song and project model to mutate.
	/// @return Error::NONE on success.
	virtual Error apply(Context& ctx) = 0;

	/// @brief Snapshot-boundary event feed, emitted through the single dispatch point after a successful apply().
	///
	/// Default no-op; an Edit overrides it to publish its model-changed event (its durable {address, value}) for
	/// the engine to turn into a snapshot patch. The in-line engine poke in apply() still runs; the event is a
	/// parallel consumer. Off-RT (Edits are UI/off-audio-thread constructs).
	///
	/// @param ctx The song and project model, as passed to apply().
	virtual void emitEvent(Context& /*ctx*/) {}
};

/// @brief The single dispatch point every Edit goes through.
///
/// Applies the edit and, on success, emits its model-changed event (see Edit::emitEvent) for the engine to turn
/// into a snapshot update.
///
/// @param ctx  The song and project model to mutate.
/// @param edit The Edit to apply.
/// @return The Error from Edit::apply.
Error apply(Context& ctx, Edit& edit);

} // namespace deluge::edits
