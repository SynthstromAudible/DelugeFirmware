#pragma once

#include "definitions_cxx.hpp"
#include "model/consequence/consequence.h"
#include "model/edits/reversible_edit.h"
import std.compat;

/// @brief One ReversibleEdit's inverse (an Edit's own way back, or record pairs), held in an Action's record list.
///
/// The only kind of undo record: a step's records undo and redo in the list's reverse order, pass by pass
/// (Consequence::revert_pass). Its revert applies the inverse and keeps the inverse that apply returns, which points
/// the other way.
class ConsequenceEdit final : public Consequence {
public:
	/// @param inverse The Edit that undoes the step's edit; not empty.
	explicit ConsequenceEdit(deluge::edits::Inverse inverse);

	/// @brief Applies the held inverse to the song @p model_stack names, and keeps the inverse it returns.
	///
	/// The adapter between the legacy walk and an Edit: the only place a ReversibleEdit's context is read from a
	/// ModelStack. @p time is unused, since the held inverse already points the right way.
	/// @return The inverse's error, with the inverse kept; Error::INSUFFICIENT_RAM when no inverse is held. When the
	///         mutation is done but no inverse could be made for the next revert, Error::NONE with the history marked
	///         broken (ActionLogger::note_record_failed), so the rest of the step still reverts.
	Error revert(TimeType time, ModelStack* model_stack) override;
	/// @brief The held inverse's ReversibleEdit::revert_early.
	void revert_early(Song& song) const override {
		if (inverse_) {
			inverse_->revert_early(song);
		}
	}

	/// @return The held inverse's refusal in @p song (ReversibleEdit::refusal); Error::NONE when none is held.
	[[nodiscard]] Error revert_refusal(Song& song, const deluge::project::Baselines* step_end,
	                                   deluge::edits::LaneStates* lane_states,
	                                   deluge::edits::RecordStates* record_states) const override;
	/// @return The held inverse's ReversibleEdit::may_refuse.
	[[nodiscard]] bool revert_may_refuse() const noexcept override { return inverse_ && inverse_->may_refuse(); }
	/// @brief The held inverse's ReversibleEdit::end_baselines.
	void revert_end_baselines(const deluge::project::Baselines& from, deluge::project::Baselines& into) const override {
		if (inverse_) {
			inverse_->end_baselines(from, into);
		}
	}
	/// @return The held inverse's ReversibleEdit::frees_slots or leads_step.
	[[nodiscard]] bool reverts_first() const noexcept override {
		return inverse_ && (inverse_->frees_slots() || inverse_->leads_step());
	}
	/// @return The held inverse's ReversibleEdit::follows_versions.
	[[nodiscard]] bool reverts_last() const noexcept override { return inverse_ && inverse_->follows_versions(); }
	/// @return The held inverse's ReversibleEdit::follows_lane_record.
	[[nodiscard]] bool follows_lane_record() const noexcept override {
		return inverse_ && inverse_->follows_lane_record();
	}
	/// @return The held inverse's ReversibleEdit::is_lane_record.
	[[nodiscard]] bool is_lane_record() const noexcept override { return inverse_ && inverse_->is_lane_record(); }

	/// @return Its own bytes and the held inverse's.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override {
		return sizeof(*this) + (inverse_ ? inverse_->memory_bytes() : 0);
	}

	/// @return The held inverse's merge key, or nullopt.
	[[nodiscard]] std::optional<deluge::edits::MergeKey> merge_key() const noexcept;
	/// @return The held inverse's merge scope, or 0.
	[[nodiscard]] uint64_t merge_scope() const noexcept { return inverse_ ? inverse_->merge_scope() : 0; }
	/// @return The held inverse, or null.
	[[nodiscard]] deluge::edits::ReversibleEdit* inverse() noexcept { return inverse_.get(); }
	/// @return The held inverse, or null.
	[[nodiscard]] const deluge::edits::ReversibleEdit* inverse() const noexcept { return inverse_.get(); }

private:
	deluge::edits::Inverse inverse_;
};
