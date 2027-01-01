#include "model/edits/reversible_edit.h"
#include "model/project_bridge/param_stack.h"
#include "modulation/params/param_behaviour.h"
#include "project/capture_stores.h"
#include "project/doc_note_row.h"

import std.compat;
import deluge.project.change_feed;
import deluge.project.transaction;

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "memory/memory_allocator_interface.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/unlisted_clips.h"
#include "model/consequence/consequence.h"
#include "model/consequence/consequence_edit.h"
#include "model/edits/edit.h"
#include "model/edits/record_pairs.h"
#include "model/edits/recording.h"
#include "model/instrument/kit_reconciler.h"
#include "model/project_bridge/mapping_bridge.h"
#include "model/song/song.h"
#include "modulation/automation/record_events.h"
#include "modulation/params/lane_publication.h"
#include "project/baselines.h"
#include "project/captured_versions.h"
#include "project/lane_write_scope.h"
#include "project/param_address.h"
#include "project/param_layers.h"
#include "project/shared.h"
#include "util/exceptions.h"

import deluge.base.contract;

using namespace deluge::site::literals;

namespace deluge::edits {

void InverseDelete::operator()(ReversibleEdit* edit) const noexcept {
	if (edit != nullptr) {
		edit->~ReversibleEdit();
		delugeDealloc(edit);
	}
}

namespace {

/// @return The inverse in @p step that edits keyed @p key and scoped @p scope merge into, or null.
ReversibleEdit* merge_target(const Action& step, MergeKey key, uint64_t scope) {
	for (Consequence* consequence = step.firstConsequence; consequence != nullptr; consequence = consequence->next) {
		if (consequence->type == Consequence::CONSEQUENCE_EDIT) {
			auto* record = static_cast<ConsequenceEdit*>(consequence);
			if (record->merge_key() == key && record->merge_scope() == scope) {
				return record->inverse();
			}
		}
	}
	return nullptr;
}

/// @return The inverse in @p step that @p edit (or an inverse) merges into: of its key and scope, and editing what it
/// does; or null.
ReversibleEdit* merge_target(const Action& step, const ReversibleEdit& edit) {
	const std::optional<MergeKey> key = edit.merge_key();
	if (!key) {
		return nullptr;
	}
	const uint64_t scope = edit.merge_scope();
	for (Consequence* consequence = step.firstConsequence; consequence != nullptr; consequence = consequence->next) {
		if (consequence->type == Consequence::CONSEQUENCE_EDIT) {
			auto* record = static_cast<ConsequenceEdit*>(consequence);
			ReversibleEdit* inverse = record->inverse();
			if (record->merge_key() == *key && record->merge_scope() == scope && inverse != nullptr
			    && inverse->same_target(edit)) {
				return inverse;
			}
		}
	}
	return nullptr;
}

} // namespace

namespace {

/// Adds @p inverse to @p step as a record of its own; an empty one, or no room, breaks the history.
void add_inverse(Action& step, Inverse inverse) {
	if (!inverse) {
		actionLogger.note_record_failed();
		return;
	}
	ConsequenceRecord record = make_consequence<ConsequenceEdit>(std::move(inverse));
	if (!record) {
		actionLogger.note_record_failed();
		return;
	}
	step.add_consequence(std::move(record));
}

/// @return @p step's lane record (RecordPairs::set_lanes), or null.
RecordPairs* lane_record_of(Action& step) {
	for (Consequence* c = step.firstConsequence; c != nullptr; c = c->next) {
		if (c->type == Consequence::CONSEQUENCE_EDIT) {
			ReversibleEdit* inverse = static_cast<ConsequenceEdit*>(c)->inverse();
			if (inverse != nullptr && inverse->is_lane_record()) {
				return static_cast<RecordPairs*>(inverse);
			}
		}
	}
	return nullptr;
}

/// @return @p step's lane records standing newer than @p record (earlier in the list, which runs newest first),
///         newest first; none where @p record is not in the step.
std::vector<RecordPairs*> lane_records_newer_than(Action& step, const ReversibleEdit& record) {
	std::vector<RecordPairs*> newer;
	for (Consequence* c = step.firstConsequence; c != nullptr; c = c->next) {
		if (c->type != Consequence::CONSEQUENCE_EDIT) {
			continue;
		}
		ReversibleEdit* inverse = static_cast<ConsequenceEdit*>(c)->inverse();
		if (inverse == &record) {
			return newer;
		}
		if (inverse != nullptr && inverse->is_lane_record()) {
			newer.push_back(static_cast<RecordPairs*>(inverse));
		}
	}
	return {};
}

/// @return Whether @p edit, undoing itself, merges its undo into a record standing older in @p step than a lane record
///         of the step: the lanes it writes that such a lane record holds follow it there (follow_held_lanes), so its
///         frame keeps what it notes.
bool follows_held_lanes(Action& step, const ReversibleEdit& edit) {
	const ReversibleEdit* target = merge_target(step, edit);
	return target != nullptr && !lane_records_newer_than(step, *target).empty();
}

/// @brief The lanes in @p captured, noted by an edit whose undo merges into @p target (follows_held_lanes), each
///        folded into the newest lane record standing newer than @p target that holds it: its pair takes the lane as
///        the edit left it, so an undo that reverts that lane record before @p target finds the lane at its after, and
///        an older lane record meets it as the newer ones leave it. What else the edit's frame noted is the edit's
///        inverse's alone.
void follow_held_lanes(Action& step, ::Song& song, project::CapturedVersions captured, const ReversibleEdit* target) {
	song.live.feed.deliver(project::Change{captured, project::Cause::Write}); // whatever of it a lane record takes
	if (target == nullptr || captured.empty()) {
		return;
	}
	const std::vector<RecordPairs*> held = lane_records_newer_than(step, *target);
	if (held.empty()) {
		return;
	}
	std::vector<project::CapturedVersions> lanes(held.size());
	for (auto& pair : captured.template of<project::ParamLaneRecords>()) {
		for (std::size_t i = 0; i < held.size(); ++i) {
			if (std::ranges::contains(held[i]->pairs().of<project::ParamLaneRecords>(), pair.key,
			                          &project::VersionPair<project::ParamAddress, project::DocAutoParam>::key)) {
				lanes[i].template of<project::ParamLaneRecords>().push_back(std::move(pair));
				break;
			}
		}
	}
	for (std::size_t i = 0; i < held.size(); ++i) {
		if (lanes[i].empty()) {
			continue;
		}
		try {
			static_cast<void>(held[i]->fold(std::move(lanes[i]), song)); // FoldRule::Always takes every pair
		} catch (deluge::exception&) {
			actionLogger.note_record_failed();
		}
	}
}

/// @return Whether a record other than record pairs stands newer in @p step than its lane record @p lanes: an inverse
///         whose undo reads the lanes as they were when it was made, before what a later edit wrote of them.
bool undone_before(const Action& step, const RecordPairs& lanes) {
	for (const Consequence* c = step.firstConsequence; c != nullptr; c = c->next) {
		if (c->type != Consequence::CONSEQUENCE_EDIT) {
			return true;
		}
		const ReversibleEdit* inverse = static_cast<const ConsequenceEdit*>(c)->inverse();
		if (inverse == &lanes) {
			return false;
		}
		if (inverse == nullptr || inverse->merge_key() != MergeKey::RECORD_PAIRS) {
			return true;
		}
	}
	return false;
}

/// @return The record pairs of @p step, its lane record aside, that hold @p lane's pair, or that made or dropped the
///         melodic row it is on; null where none does.
RecordPairs* frame_record_holding(Action& step, const project::ParamAddress& lane) {
	for (Consequence* c = step.firstConsequence; c != nullptr; c = c->next) {
		if (c->type != Consequence::CONSEQUENCE_EDIT) {
			continue;
		}
		ReversibleEdit* inverse = static_cast<ConsequenceEdit*>(c)->inverse();
		if (inverse == nullptr || inverse->merge_key() != MergeKey::RECORD_PAIRS || inverse->is_lane_record()) {
			continue;
		}
		auto& record = static_cast<RecordPairs&>(*inverse);
		const project::CapturedVersions& pairs = record.pairs();
		if (std::ranges::contains(pairs.template of<project::ParamLaneRecords>(), lane,
		                          &project::PairsOf<project::ParamLaneRecords>::value_type::key)) {
			return &record;
		}
		const bool made_its_row =
		    std::ranges::any_of(pairs.template of<project::NoteRowRecords>(), [&](const auto& pair) {
			    if (!pair.before == !pair.after) {
				    return false;
			    }
			    const project::DocNoteRow& row = pair.before ? *pair.before : *pair.after;
			    return project::OwnerId::note_row(std::to_underlying(pair.key.clip), row.y) == lane.owner;
		    });
		if (made_its_row) {
			return &record;
		}
	}
	return nullptr;
}

/// @brief Takes the lane pairs out of @p captured into @p step's lane record (RecordPairs::set_lanes): its newest,
///        made where the step holds none, or where an inverse stands newer than it (undone_before), so this edit's
///        lanes go back before that inverse does. The lanes of a melodic row the frame makes or drops stay with the
///        row's pair: one record judges both before restoring either, so an undo drops the row its lanes are on and a
///        redo makes it before its lanes go back.
void hold_lanes(Action& step, ::Song& song, project::CapturedVersions& captured, FoldRule rule) {
	// A lane whose param records no unautomated change (the tempo, which its setting's record holds) is no step's
	// while it stays unautomated
	std::erase_if(captured.template of<project::ParamLaneRecords>(), [&](const auto& pair) {
		const bool unautomated =
		    (!pair.before || pair.before->nodes().empty()) && (!pair.after || pair.after->nodes().empty());
		if (!unautomated) {
			return false;
		}
		const std::optional<bridge::LaneTarget> lane = bridge::lane_exact_found(song, pair.key);
		return lane && !modulation::params::records_unautomated_change(lane->kind, lane->param_id);
	});
	std::vector<project::OwnerId> come_and_go;
	for (const auto& pair : captured.template of<project::NoteRowRecords>()) {
		if (!pair.before != !pair.after) {
			const project::DocNoteRow& row = pair.before ? *pair.before : *pair.after;
			come_and_go.push_back(project::OwnerId::note_row(std::to_underlying(pair.key.clip), row.y));
		}
	}
	auto& kept = captured.template of<project::ParamLaneRecords>();
	const auto to_lane_record = std::ranges::partition(
	    kept, [&](const auto& pair) { return std::ranges::contains(come_and_go, pair.key.owner); });
	project::CapturedVersions lanes;
	for (auto it = to_lane_record.begin(); it != to_lane_record.end(); ++it) {
		// A lane an earlier frame's pairs hold, or whose row they made, goes on in that record: one lane, one pair
		if (RecordPairs* holder = frame_record_holding(step, it->key); holder != nullptr) {
			project::CapturedVersions one;
			one.template of<project::ParamLaneRecords>().push_back(std::move(*it));
			try {
				// A lane a write between changed (FoldRule::Continues) goes to the lane record instead
				project::CapturedVersions rest = holder->fold(std::move(one), song, rule);
				for (auto& pair : rest.template of<project::ParamLaneRecords>()) {
					lanes.template of<project::ParamLaneRecords>().push_back(std::move(pair));
				}
			} catch (deluge::exception&) {
				actionLogger.note_record_failed();
			}
			continue;
		}
		lanes.template of<project::ParamLaneRecords>().push_back(std::move(*it));
	}
	kept.erase(to_lane_record.begin(), to_lane_record.end());
	if (lanes.empty()) {
		return;
	}
	if (RecordPairs* held = lane_record_of(step); held != nullptr && !undone_before(step, *held)) {
		try {
			lanes = held->fold(std::move(lanes), song, rule);
		} catch (deluge::exception&) {
			actionLogger.note_record_failed();
			return;
		}
		if (lanes.empty()) {
			return;
		}
	}
	// A lane record of their own: the step's first, one an inverse stands newer than, or (FoldRule::Continues) one for
	// the lanes a write between changed, newer than the record that would not take them
	Inverse pairs = make_inverse<RecordPairs>(std::move(lanes), &song);
	if (pairs) {
		static_cast<RecordPairs&>(*pairs).set_lanes();
	}
	add_inverse(step, std::move(pairs));
}

} // namespace

namespace {

/// @return The oldest of @p step's record pairs holding a pair of lane @p address (the step's undo gives back its
///         before), or null where none does.
RecordPairs* oldest_holding_lane(Action& step, const project::ParamAddress& address) {
	RecordPairs* oldest = nullptr;
	for (Consequence* c = step.firstConsequence; c != nullptr; c = c->next) {
		if (c->type != Consequence::CONSEQUENCE_EDIT) {
			continue;
		}
		ReversibleEdit* const inverse = static_cast<ConsequenceEdit*>(c)->inverse();
		if (inverse != nullptr && inverse->merge_key() == MergeKey::RECORD_PAIRS
		    && std::ranges::contains(static_cast<RecordPairs*>(inverse)->pairs().of<project::ParamLaneRecords>(),
		                             address,
		                             &project::VersionPair<project::ParamAddress, project::DocAutoParam>::key)) {
			oldest = static_cast<RecordPairs*>(inverse); // the list runs newest first
		}
	}
	return oldest;
}

} // namespace

void hold_baseline_overflow(Action& step, ::Song& song, const BaselineOverflow& overflow) {
	project::CapturedVersions added;
	for (const project::ParamAddress& address :
	     project::lanes_of_baseline(song.project, overflow.owner, overflow.space, overflow.id)) {
		if (RecordPairs* const held = oldest_holding_lane(step, address)) {
			(void)held->shift_lane_before(address, overflow.rest);
			continue;
		}
		const project::Shared<project::DocAutoParam> live = project::ParamLaneRecords::live(song.project, address);
		if (!live) {
			continue;
		}
		project::DocAutoParam back = *live;
		back.clip_offset = project::add_saturating(back.clip_offset, overflow.rest);
		added.of<project::ParamLaneRecords>().push_back(
		    {.key = address, .before = project::Shared<project::DocAutoParam>::make(std::move(back)), .after = live});
	}
	if (!added.empty()) {
		record_pairs(step, song, std::move(added));
	}
}

void record_pairs(Action& step, ::Song& song, project::CapturedVersions captured, std::optional<RunKey> run,
                  FoldRule rule) {
	// The engine's followers hear the write whole, before the step keeps what it keeps of it
	song.live.feed.deliver(project::Change{captured, project::Cause::Write});
	// A row made or dropped in a kit clip whose order the write left unnoted (the rows an instrument change makes, or
	// a clip copy's) is no step's to make or drop: what made it brings it back (the copy kept whole). A kit row edit
	// notes its clip's order (RowOrderRecords), and its rows then come and go by their records.
	const auto& orders = captured.template of<project::RowOrderRecords>();
	std::erase_if(captured.template of<project::NoteRowRecords>(), [&](const auto& pair) {
		return (!pair.before || !pair.after) && !song.project.orders_rows_by_pitch(pair.key.clip)
		       && std::ranges::none_of(
		           orders, [&](const auto& order) { return order.key == std::to_underlying(pair.key.clip); });
	});
	if (captured.empty()) {
		return;
	}
	// The step's lane pairs are a record of their own (RecordPairs::set_lanes), added before this frame's other pairs
	// so it stands older than them: the step's lane record takes them in wherever it stands
	hold_lanes(step, song, captured, rule);
	if (captured.empty()) {
		// An edit of lanes alone (a lane shift): its run is the lane record's, which holds_run() finds
		if (RecordPairs* held = run ? lane_record_of(step) : nullptr; held != nullptr && !held->run()) {
			held->set_run(*run);
		}
		return;
	}
	// The step's newest record (its lane record aside), when it is record pairs, takes these in: the step keeps each
	// record's oldest version
	Consequence* newest = step.firstConsequence;
	if (newest != nullptr && newest->type == Consequence::CONSEQUENCE_EDIT) {
		const ReversibleEdit* inverse = static_cast<ConsequenceEdit*>(newest)->inverse();
		if (inverse != nullptr && inverse->is_lane_record()) {
			newest = newest->next;
		}
	}
	if (newest != nullptr && newest->type == Consequence::CONSEQUENCE_EDIT) {
		ReversibleEdit* inverse = static_cast<ConsequenceEdit*>(newest)->inverse();
		if (inverse != nullptr && inverse->merge_key() == MergeKey::RECORD_PAIRS) {
			if (run && !static_cast<RecordPairs*>(inverse)->run()) {
				static_cast<RecordPairs*>(inverse)->set_run(*run); // the run's first pairs
			}
			try {
				captured = static_cast<RecordPairs*>(inverse)->fold(std::move(captured), song, rule);
			} catch (deluge::exception&) {
				actionLogger.note_record_failed();
				return;
			}
			if (captured.empty()) {
				return;
			}
		}
	}
	// A record of their own: the step's first, one newer than a record that is not record pairs, or
	// (FoldRule::Continues) one for the records a write between changed, newer than the record that would not take them
	Inverse pairs = make_inverse<RecordPairs>(std::move(captured), &song);
	if (pairs && run) {
		static_cast<RecordPairs&>(*pairs).set_run(*run);
	}
	add_inverse(step, std::move(pairs));
}

void lead_newest_pairs(Action& step) {
	Consequence* newest = step.firstConsequence;
	// The pairs that lead are the step's others: its lane record keeps its place (RecordPairs::set_lanes)
	if (newest != nullptr && newest->type == Consequence::CONSEQUENCE_EDIT) {
		const ReversibleEdit* inverse = static_cast<ConsequenceEdit*>(newest)->inverse();
		if (inverse != nullptr && inverse->is_lane_record()) {
			newest = newest->next;
		}
	}
	if (newest != nullptr && newest->type == Consequence::CONSEQUENCE_EDIT) {
		ReversibleEdit* inverse = static_cast<ConsequenceEdit*>(newest)->inverse();
		if (inverse != nullptr && inverse->merge_key() == MergeKey::RECORD_PAIRS) {
			auto& leading = static_cast<RecordPairs&>(*inverse);
			leading.set_leads();
			// A clip an older record of the step lists or takes away goes back with that record alone: its pairs the
			// leading record holds (its place moved to a track the leading pairs make, its fields) join that record's,
			// so neither way finds the clip where the other record left it. A record between the two holding pairs of
			// that clip would then revert with the clip past them: none may (E496).
			std::vector<const RecordPairs*> between;
			for (Consequence* older = newest->next; older != nullptr; older = older->next) {
				if (older->type != Consequence::CONSEQUENCE_EDIT) {
					continue;
				}
				ReversibleEdit* held = static_cast<ConsequenceEdit*>(older)->inverse();
				if (held == nullptr || held->merge_key() != MergeKey::RECORD_PAIRS || held->is_lane_record()) {
					continue;
				}
				auto& record = static_cast<RecordPairs&>(*held);
				for (const auto& pair : record.pairs().of<project::ClipPlaceRecords>()) {
					if (leading.holds_pairs_of(pair.key)) {
						deluge::contract::check(
						    std::ranges::none_of(
						        between, [&](const RecordPairs* other) { return other->holds_pairs_of(pair.key); }),
						    "E496"_f);
					}
				}
				record.take_clips_of(leading);
				between.push_back(&record);
			}
		}
	}
}

void fold_into_newest(::Song& song, project::CapturedVersions captured) {
	if (captured.empty()) {
		return;
	}
	if (actionLogger.preview_open()) {
		// What a preview's work writes (a claim landing, a render's mapping) is the preview's: its step, opened by
		// the first such write when nothing has landed yet, rather than an older gesture's
		const RunKey run{.key = MergeKey::Preview, .scope = actionLogger.preview_serial()};
		Action* step = actionLogger.firstAction[BEFORE];
		if (step == nullptr || !holds_run(*step, run)) {
			actionLogger.closeAction(actionLogger.preview_type());
			step = actionLogger.getNewAction(actionLogger.preview_type(), ActionAddition::NOT_ALLOWED);
		}
		if (step != nullptr) {
			record_pairs(*step, song, std::move(captured), run);
		}
		else {
			song.live.feed.deliver(project::Change{captured, project::Cause::Write}); // made, though no step takes it
			actionLogger.note_record_failed(); // no step of the preview's could open: no older step takes its write
		}
		return;
	}
	Action* const newest = actionLogger.firstAction[BEFORE];
	if (newest == nullptr) {
		song.live.feed.deliver(project::Change{captured, project::Cause::Write}); // no step takes it, but it is made
		actionLogger.deleteLog(AFTER);                  // a redo would find the records changed behind it
		song.live.drum_hibernation.let_go_unheld(song); // no step holds what it replaced
		song.live.parked.let_go_unheld_unparkable(song);
		song.live.unlisted_clips.let_go_unheld(song); // nor a clip it removed
		return;
	}
	actionLogger.deleteLog(AFTER);
	record_pairs(*newest, song, std::move(captured));
	settle_kept_drums(song);
}

void settle_kept_drums(::Song& song) {
	if (!recording_open() && !actionLogger.reverting() && !actionLogger.preview_open()) {
		song.live.drum_hibernation.settle(song);
	}
}

bool land_render_mapping_writes(::Song& song, bridge::OverflowReconcile reconcile) {
	if (recording_open() || project::current_lane_write()) {
		return bridge::applyPendingMappingOps(song, reconcile);
	}
	project::Transaction transaction{song.project};
	bool owed = false;
	{
		const RecordInto recording{transaction};
		const project::LaneWriteScope scope{project::LaneWrite::Edit};
		owed = bridge::applyPendingMappingOps(song, reconcile);
	}
	fold_into_newest(song, transaction.take());
	return owed;
}

void record_inverse(Action& step, Inverse inverse) {
	if (inverse) {
		if (ReversibleEdit* target = merge_target(step, *inverse)) {
			if (!target->absorb(*inverse)) {
				actionLogger.note_record_failed();
			}
			return;
		}
	}
	add_inverse(step, std::move(inverse));
}

bool holds_run(const Action& step, const RunKey& run) {
	for (Consequence* consequence = step.firstConsequence; consequence != nullptr; consequence = consequence->next) {
		if (consequence->type == Consequence::CONSEQUENCE_EDIT) {
			const ReversibleEdit* inverse = static_cast<ConsequenceEdit*>(consequence)->inverse();
			if (inverse != nullptr && inverse->merge_key() == MergeKey::RECORD_PAIRS
			    && static_cast<const RecordPairs*>(inverse)->run() == run) {
				return true;
			}
		}
	}
	return false;
}

namespace {

/// @brief A plain Edit as a versioned one: its undo is the versions of the records it replaced, but for the param
///        stores. A plain Edit's param manager writes are held by its own consequences (lane records, inverses), so
///        edits::apply shields them (ParamStoresShield) and no pair holds them: an entry such an Edit made stays,
///        empty, after its undo.
class EditInStep final : public ReversibleEdit {
public:
	explicit EditInStep(Edit& edit) : edit_{edit} {}
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override {
		if (const Error error = edits::apply(ctx, edit_); error != Error::NONE) {
			return std::unexpected{error};
		}
		return Inverse{};
	}
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	Edit& edit_;
};

/// Applies @p edit and records its inverse in @p step; the caller holds the dispatch's transaction.
Error apply_and_record_in(Context& ctx, ReversibleEdit& edit, Action* step, std::optional<RunKey> run) {
	Action* const outer_step = ctx.step;
	ctx.step = step;
	// With no step the history cannot hold the write: a lane it writes clears the history (LaneWrite::Unrecorded)
	// With a step, the owner records the edit replaces are noted into a transaction of its own; a versioned edit's step
	// holds them as its undo, and any other edit records nothing, keeping its writes from an outer versioned edit's,
	// its own inverse undoing them (a lane the step's lane record holds follows it there: follow_held_lanes)
	std::optional<project::Transaction> kept;
	std::expected<Inverse, Error> inverse = [&]() -> std::expected<Inverse, Error> {
		if (step == nullptr) {
			const project::LaneWriteScope scope{project::LaneWrite::Unrecorded};
			return edit.apply(ctx);
		}
		const project::LaneWriteScope scope{project::LaneWrite::Edit};
		if (edit.versioned() || follows_held_lanes(*step, edit)) {
			kept.emplace(ctx.model);
			const RecordInto recording = RecordInto::nested(*kept);
			const InTransaction in{ctx, &*kept};
			return edit.apply(ctx);
		}
		const RecordNothing recording{ctx.model};
		const InTransaction in{ctx, nullptr};
		return edit.apply(ctx);
	}();
	project::CapturedVersions captured = kept ? kept->take() : project::CapturedVersions{};
	ctx.step = outer_step;
	if (!inverse) {
		return inverse.error();
	}
	if (step == nullptr) {
		if (edit.versioned()) {
			// No step holds what it replaced: a row it took away can come back no more
			ctx.song.live.drum_hibernation.let_go_unheld(ctx.song);
			ctx.song.live.parked.let_go_unheld_unparkable(ctx.song); // nor a track it took away
			ctx.song.live.unlisted_clips.let_go_unheld(ctx.song);    // nor a clip it removed
		}
		return Error::NONE;
	}
	if (edit.versioned()) {
		if (*inverse) {
			// An inverse beside the versions (what no record holds) merges as any does, with the one of its kind
			if (ReversibleEdit* target = merge_target(*step, **inverse)) {
				if (!target->absorb(**inverse)) {
					actionLogger.note_record_failed();
				}
			}
			else {
				add_inverse(*step, std::move(*inverse));
			}
		}
		record_pairs(*step, ctx.song, std::move(captured), run);
		return Error::NONE;
	}
	ReversibleEdit* const target = merge_target(*step, edit);
	follow_held_lanes(*step, ctx.song, std::move(captured), target);
	if (target != nullptr) {
		// The step's oldest state is the one undo restores; the older inverse takes in what it needs of this one
		if (!*inverse || !target->absorb(**inverse)) {
			actionLogger.note_record_failed();
		}
	}
	else {
		add_inverse(*step, std::move(*inverse));
	}
	return Error::NONE;
}

/// apply_and_record_in, then the history settles: an outermost edit's step holds what it will (an edit inside another's
/// capture leaves that to the outer one).
Error apply_and_record(Context& ctx, ReversibleEdit& edit, Action* step, std::optional<RunKey> run = std::nullopt) {
	const Error error = apply_and_record_in(ctx, edit, step, run);
	settle_kept_drums(ctx.song);
	return error;
}

} // namespace

Error apply(Context& ctx, ReversibleEdit& edit, Action* step) {
	deluge::modulation::LaneOperation operation;   // its lanes published for the render once it is whole
	deluge::modulation::commitRecording(ctx.song); // an Edit sees, and lands after, every value recorded
	return apply_and_record(ctx, edit, step);
}

Error apply(Context& ctx, ReversibleEdit& edit, Action* step, const RunKey& run) {
	deluge::modulation::LaneOperation operation;
	deluge::modulation::commitRecording(ctx.song);
	return apply_and_record(ctx, edit, step, edit.versioned() ? std::optional{run} : std::nullopt);
}

namespace {

/// apply(Context&, ReversibleEdit&, StepOpening, Action**), for @p edit of the run @p run (none for an edit that keeps
/// its own merge key). A plain edit of a preview's run (@p marks) joins the run's step, and the step it lands in is
/// marked the run's: empty pairs holding the run, which the run's later pairs take in.
Error apply_opening(Context& ctx, ReversibleEdit& edit, const StepOpening& opening, Action** step,
                    std::optional<RunKey> run, std::optional<RunKey> marks = std::nullopt) {
	deluge::modulation::LaneOperation operation;
	deluge::modulation::commitRecording(ctx.song); // first: committing a take's values can open a step of its own
	if (opening.require_step && !opening.owner && !actionLogger.may_open_step(opening.type)) {
		if (step != nullptr) {
			*step = nullptr;
		}
		return Error::UNSPECIFIED; // refused before asking for a step, which would drop what there is to redo
	}
	const Action* const newest = actionLogger.firstAction[BEFORE];
	if (!opening.owner && opening.join_same_scope_only && newest != nullptr && newest->type == opening.type) {
		const std::optional<MergeKey> key = edit.merge_key();
		const std::optional<RunKey> of = run ? run : marks;
		const bool joins = of ? holds_run(*newest, *of) : key && merge_target(*newest, *key, edit.merge_scope());
		if (!joins) {
			actionLogger.closeAction(opening.type); // another row's or clip's run: a step of its own
		}
	}
	Action* const opened = opening.owner ? actionLogger.step_for(opening.type, *opening.owner)
	                                     : actionLogger.getNewAction(opening.type, opening.addition);
	if (opened == nullptr && opening.require_step) {
		if (step != nullptr) {
			*step = nullptr;
		}
		return Error::UNSPECIFIED; // refused: nothing changed
	}
	const Error error = apply_and_record(ctx, edit, opened, run);
	if (error == Error::NONE && marks && opened != nullptr && !holds_run(*opened, *marks)) {
		Inverse mark = make_inverse<RecordPairs>(project::CapturedVersions{}, &ctx.song);
		if (mark) {
			static_cast<RecordPairs&>(*mark).set_run(*marks);
			add_inverse(*opened, std::move(mark));
		}
		else {
			actionLogger.note_record_failed();
		}
	}
	if ((error != Error::NONE || run) && opened != nullptr && opened != newest
	    && opened == actionLogger.firstAction[BEFORE]) {
		actionLogger.drop_newest_step_if_empty(); // the step opened for an edit that changed nothing
	}
	if (error == Error::NONE && opened == nullptr && opening.break_history_without_step) {
		actionLogger.note_record_failed(); // done with no undo: older steps must not replay onto it
	}
	if (step != nullptr) {
		*step = error == Error::NONE ? opened : nullptr;
	}
	return error;
}

} // namespace

Error apply(Context& ctx, ReversibleEdit& edit, StepOpening opening, Action** step) {
	// A versioned edit's run is its pairs': an inverse of its own merges by its merge key. A preview's step holds a
	// plain edit it lands too, which marks the step the preview's
	if (!edit.versioned() && opening.run && opening.run->key == MergeKey::Preview) {
		return apply_opening(ctx, edit, opening, step, std::nullopt, opening.run);
	}
	if (!edit.versioned()) {
		return apply_opening(ctx, edit, opening, step, std::nullopt);
	}
	// A versioned edit with no run named runs by its merge key: its turns on one row or clip are one run of pairs
	std::optional<RunKey> run = opening.run;
	if (const std::optional<MergeKey> key = edit.merge_key(); !run && key) {
		run = RunKey{.key = *key, .scope = edit.merge_scope()};
	}
	return apply_opening(ctx, edit, opening, step, run);
}

namespace {

/// The step the plain Edit being applied joins, while it applies.
Action* joined_step = nullptr;

/// @brief For its life, @ref joined_step is the newest step where @p opening joins it, as getNewAction() would.
class JoinedStep {
public:
	explicit JoinedStep(const StepOpening& opening) noexcept : outer_{joined_step} {
		if (opening.owner) {
			joined_step = actionLogger.open_step_of(*opening.owner); // a recording pass's step, where it has one open
			return;
		}
		Action* const newest = actionLogger.firstAction[BEFORE];
		joined_step = newest != nullptr && newest->openForAdditions && newest->type == opening.type
		                      && opening.addition == ActionAddition::ALLOWED && !opening.join_same_scope_only
		                  ? newest
		                  : nullptr;
	}
	~JoinedStep() { joined_step = outer_; }
	JoinedStep(const JoinedStep&) = delete;
	JoinedStep& operator=(const JoinedStep&) = delete;
	JoinedStep(JoinedStep&&) = delete;
	JoinedStep& operator=(JoinedStep&&) = delete;

private:
	Action* outer_;
};

} // namespace

bool joined_step_holds_lane(const project::ParamAddress& address) noexcept {
	const RecordPairs* const held = joined_step != nullptr ? lane_record_of(*joined_step) : nullptr;
	return held != nullptr
	       && std::ranges::contains(held->pairs().of<project::ParamLaneRecords>(), address,
	                                &project::VersionPair<project::ParamAddress, project::DocAutoParam>::key);
}

Error apply(Context& ctx, Edit& edit, StepOpening opening, Action** step) {
	if (opening.owner) {
		const JoinedStep joined{opening};
		EditInStep in_step{edit};
		return apply_opening(ctx, in_step, opening, step, opening.run);
	}
	if (recording_open()) {
		// Inside another edit's step (its transaction is open): this edit is part of that one, which holds what it
		// replaces
		if (step != nullptr) {
			*step = nullptr;
		}
		return apply(ctx, edit);
	}
	deluge::modulation::LaneOperation operation;
	deluge::modulation::commitRecording(ctx.song); // first: committing a take's values can open a step of its own
	// The table writes the render queued are no gesture's: they land before the step's transaction, folding into the
	// newest
	(void)land_render_mapping_writes(ctx.song);
	if (opening.require_step && !actionLogger.may_open_step(opening.type)) {
		if (step != nullptr) {
			*step = nullptr;
		}
		return Error::UNSPECIFIED; // refused before anything changed, keeping what there is to redo
	}
	// The edit first, its records noted; the step opens after, and only for an edit that changed a record a step holds:
	// one that changed nothing, or only what no step holds yet, leaves the history (and what there is to redo) alone
	project::CapturedVersions captured;
	Error error = Error::NONE;
	{
		const JoinedStep joined{opening};
		project::Transaction transaction{ctx.model};
		{
			const RecordInto recording{transaction};
			const project::LaneWriteScope scope{project::LaneWrite::Edit};
			const InTransaction in{ctx, &transaction};
			error = edit.apply(ctx);
		}
		captured = transaction.take();
	}
	Action* opened = nullptr;
	if (!captured.empty()) {
		const Action* const newest = actionLogger.firstAction[BEFORE];
		if (opening.join_same_scope_only && newest != nullptr && newest->type == opening.type
		    && !(opening.run && holds_run(*newest, *opening.run))) {
			actionLogger.closeAction(opening.type); // another setting's run: a step of its own
		}
		opened = actionLogger.getNewAction(opening.type, opening.addition);
		if (opened != nullptr) {
			record_pairs(*opened, ctx.song, std::move(captured), opening.run);
		}
		else {
			fold_into_newest(ctx.song, std::move(captured)); // no step could open: the newest holds it
		}
	}
	if (error == Error::NONE) {
		edit.emitEvent(ctx);
	}
	if (step != nullptr) {
		*step = error == Error::NONE ? opened : nullptr;
	}
	return error;
}

} // namespace deluge::edits
