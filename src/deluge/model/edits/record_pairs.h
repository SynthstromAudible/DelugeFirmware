#pragma once

/// @file
/// @brief A step's owner records either side of it: each record's version before the step and after it, undone part by
/// part (project/parts.h, restore3) so a part changed since by a write no step recorded stays as it is.

#include "base/error.h"
#include "base/function_ref.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "plugin/types/param.h"
#include "project/capture_stores.h"
#include "project/captured_versions.h"
#include "project/doc_note_row.h"
#include "project/note_address.h"
#include "project/param_address.h"
#include "project/topology/ids.h"

import std.compat;
import deluge.project.step_retain;
import deluge.project.takes;

class Action;
class Song;

namespace deluge::edits {

/// @brief What a baseline a step gives back cannot hold in an int32 once a preset save moved it (#5425's offset shift):
///        the owner's lanes of it take the rest as their step's lane pairs (hold_baseline_overflow).
struct BaselineOverflow {
	project::OwnerId owner;
	project::ParamSpace space{project::ParamSpace::ENGINE};
	plugin::ParamId id{};
	int64_t rest{0}; ///< what each lane's clip offset takes, so its value is the one the step gives back
	friend bool operator==(const BaselineOverflow&, const BaselineOverflow&) = default;
};

/// @brief Undoes (or redoes) the owner records a step changed. A record that holds the version the step left takes
///        back the one it held before; one changed since takes back only the parts the step changed (restore3), and
///        is refused where the step and a later write changed the same part.
class RecordPairs final : public ReversibleEdit {
public:
	/// @param pairs The pairs.
	/// @param song  The song they are of: what its versions name (each kit row of a track whose kit the step changed,
	///              each drum a pair holds, each output of a track made or erased) is retained in its stores while this
	///              lives (project::StepRetain); none retains nothing.
	explicit RecordPairs(project::CapturedVersions pairs, ::Song* song = nullptr);
	RecordPairs(const RecordPairs&) = delete;
	RecordPairs& operator=(const RecordPairs&) = delete;
	RecordPairs(RecordPairs&&) = delete;
	RecordPairs& operator=(RecordPairs&&) = delete;
	/// Releases its retains: the drum of a row, and the output of a track, no other step names is let go of (an output
	/// as the pool settles it).
	~RecordPairs() override = default;

	/// @return The pairs the other way: each record's version before this apply and after it.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	[[nodiscard]] Error refusal(Context& ctx) const override;
	[[nodiscard]] bool may_refuse() const noexcept override { return !pairs_.empty(); }
	/// @return Itself, for each pair the parts its two versions do not share, the hibernated drums of the rows it
	///         holds, and the outputs it holds.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override;
	[[nodiscard]] std::optional<MergeKey> merge_key() const noexcept override { return MergeKey::RECORD_PAIRS; }
	/// @brief Takes in @p newer's pairs (a RecordPairs): each record keeps this one's before and takes @p newer's
	///        after.
	[[nodiscard]] bool absorb(ReversibleEdit& newer) override;
	/// @brief Rebases the pairs onto the records as @p ctx's model holds them now, for a step linked after the steps
	///        made since its edits (a visit's, VersionVisit::commit): each record's after is what it holds now, and
	///        its before that with only this step's changes taken back (project::put_back3), so its undo keeps what
	///        those steps changed.
	void rebase(const Context& ctx);

	/// @brief Writes into @p into each baselines record's outcome (what apply() gives back), so the step's other
	///        records are judged by the baselines it leaves; a clash writes nothing (refusal() refuses it).
	void end_baselines(const project::Baselines& from, project::Baselines& into) const override;
	/// @brief Both versions held of @p owner's baselines take the save's move, key by key, saturating: a record the
	///        save rebased is at its after version still, and gives back its before, moved as the save moved it.
	/// @return What the before versions, so moved, could not hold: the step's lanes of each take it
	///         (hold_baseline_overflow).
	std::vector<BaselineOverflow> keep_baselines(const project::OwnerId& owner, const project::DocBaselines& before,
	                                             const project::DocBaselines& after);

	/// @brief Both versions held of @p set's param manager take the save's move: each offset keeps the value it gave
	///        over @p before, over @p after (project::keep_values), so undoing gives back the values it held.
	void keep_values(const project::OwnerKey& set, const project::DocBaselines& before,
	                 const project::DocBaselines& after);

	/// @brief Takes in @p newer, as absorb(), holding the rows its versions name in @p song: by @p rule, each pair of a
	///        record it holds (FoldRule::Continues: one whose before is the after it holds) and each of a record it
	///        does not.
	/// @return The pairs it did not take: none by FoldRule::Always.
	[[nodiscard]] project::CapturedVersions fold(project::CapturedVersions newer, ::Song& song,
	                                             FoldRule rule = FoldRule::Always);
	/// @return The pairs it holds.
	[[nodiscard]] const project::CapturedVersions& pairs() const noexcept { return pairs_; }
	/// @brief Adds @p shift to the clip offset of the before version it holds of lane @p address.
	/// @return Whether it holds a pair of the lane.
	bool shift_lane_before(const project::ParamAddress& address, int64_t shift);
	/// @brief Drops its note-row and clip-field pairs of @p clips: clips the step itself removes on undo, which take
	///        their rows and fields with them (the render writes them past any version a pair could hold).
	void drop_pairs_of_clips(std::span<const project::ClipId> clips);
	/// @brief Takes in @p newer's pairs of the clips it holds a place pair of (their place, mode, audio, fields, rows
	///        and clip params): each keeps this one's before and takes @p newer's after, so a clip the step lists or
	///        takes away and then changes (a kit swap's copy, moved to the replace's track) goes back with this record
	///        alone, undo and redo alike (lead_newest_pairs).
	void take_clips_of(RecordPairs& newer);
	/// @return Whether it holds a pair of @p clip in a store keyed by a clip (its place, mode, audio, fields, rows or
	///         clip params).
	[[nodiscard]] bool holds_pairs_of(project::ClipId clip) const;
	/// @brief Adds to @p into each sample file its apply binds: an audio clip's that its record goes back to.
	void files_needed(std::vector<std::string>& into) const;
	/// @return The run its pairs are of (StepOpening::run), or none.
	[[nodiscard]] const std::optional<RunKey>& run() const noexcept { return run_; }
	/// @brief Names the run its pairs are of.
	void set_run(RunKey run) noexcept { run_ = run; }
	/// @brief Its pairs revert before the step's other records (lead_newest_pairs).
	void set_leads() noexcept { leads_ = true; }
	[[nodiscard]] bool leads_step() const noexcept override { return leads_; }
	/// @brief It holds a step's lane pairs alone (project::ParamLaneRecords): a record of their own, which stands older
	///        than the pairs of the frame that noted them (a cable's or a track's record, folded after it), so an undo
	///        puts a lane back once its owner is back, and newer than a record its frame made first (a kit row's
	///        expression set), which an undo takes back once its lanes are as it made them.
	void set_lanes() noexcept { lanes_ = true; }
	/// @return Whether it holds a step's lane pairs alone (set_lanes()).
	[[nodiscard]] bool holds_lanes() const noexcept { return lanes_; }
	[[nodiscard]] bool is_lane_record() const noexcept override { return lanes_; }

private:
	/// @brief Drops the pairs of drums the step itself made (no version before it) that it has detached since, and
	///        that no track version of the step names: a scroll's drums past, which neither undo nor redo comes back
	///        to. The step stops holding them, and their records go with them.
	void drop_passed_drums(const ::Song& song);
	/// @brief Retains in @p song's stores what its versions name (project::StepRetain), then releases what it retained
	///        before.
	void retain(::Song& song);
	/// @brief Counts into pair_bytes_ what its pairs hold.
	void count() noexcept;

	project::CapturedVersions pairs_;
	::Song* song_{nullptr};      ///< The song whose stores retain_ retains in.
	project::StepRetain retain_; ///< What its versions keep alive.
	std::optional<RunKey> run_;  ///< The run its pairs are of, or none.
	bool leads_{false};          ///< Whether its pairs revert before the step's other records.
	bool lanes_{false};          ///< Whether it holds a step's lane pairs alone (set_lanes()).
	std::size_t pair_bytes_{0};  ///< What its pairs hold (count()).
};

/// @brief Calls @p visit with each note-row pair @p step's record pairs hold, the newest record's first.
void for_each_row_pair(
    const Action& step,
    deluge::base::function_ref<void(const project::PairsOf<project::NoteRowRecords>::value_type&)> visit);

/// @return @p step's pair of the take record @p key (project::TakeRecords), or null where its record pairs hold none.
[[nodiscard]] const project::PairsOf<project::TakeRecords>::value_type* take_pair_of(const Action& step,
                                                                                     const project::TakeKey& key);

/// @return @p step's pair of @p clip's take record when it is all the step holds (a take aborted before the pass
///         recorded anything else), or null.
[[nodiscard]] const project::PairsOf<project::TakeRecords>::value_type* sole_take_of(const Action& step,
                                                                                     project::ClipId clip);

/// @brief Drops the note-row and clip-field pairs of @p clips from each of @p step's record pairs
///        (RecordPairs::drop_pairs_of_clips).
void drop_pairs_of_clips(Action& step, std::span<const project::ClipId> clips);

/// @return The row @p address names as @p step's row pairs hold it before the step (the oldest record's, where two
///         hold it), or null where they hold none or the step made it.
[[nodiscard]] const project::DocNoteRow* row_before(const Action& step, const project::NoteRowAddress& address);

/// @brief While it lives, a revert puts back leniently: a record, or a part of one, changed since stands rather than
///        clashing (project::put_back3), nothing is refused, and an inverse whose target has gone leaves what it would
///        have put back as it stands, the step's other inverses still reverting. Scopes nest.
class LenientPutBack {
public:
	LenientPutBack() noexcept;
	~LenientPutBack();
	LenientPutBack(const LenientPutBack&) = delete;
	LenientPutBack& operator=(const LenientPutBack&) = delete;
	LenientPutBack(LenientPutBack&&) = delete;
	LenientPutBack& operator=(LenientPutBack&&) = delete;
	/// @return Whether, since this scope opened, a record or part changed since stood.
	[[nodiscard]] bool kept() const noexcept;
	/// @return Whether a lenient scope is open.
	[[nodiscard]] static bool active() noexcept;
	/// @brief Notes that what an inverse would have put back stood, its target gone.
	static void note_stood() noexcept;

private:
	uint32_t kept_at_open_;
};

} // namespace deluge::edits
