#pragma once

#include "base/error.h"
#include "memory/heaps.h"
#include "model/action/step_owner.h"
#include "model/edits/edit.h"
#include "model/project_bridge/mapping_bridge.h"
#include "modulation/action/action_type.h"
#include "util/exceptions.h"
import std.compat;

class Action;
class Song;

namespace deluge::project {
struct Baselines;
struct CapturedVersions;
struct DocBaselines;
struct OwnerId;
struct OwnerKey;
} // namespace deluge::project
enum class ActionAddition;

namespace deluge::edits {

class ReversibleEdit;

/// @brief Frees an inverse made by make_inverse(): destroys it and returns its SDRAM, like every undo record.
struct InverseDelete {
	/// @param edit The inverse to free; may be null.
	void operator()(ReversibleEdit* edit) const noexcept;
};

/// @brief An owning pointer to the Edit that undoes another. Empty when there was no room to make it.
using Inverse = std::unique_ptr<ReversibleEdit, InverseDelete>;

/// @brief What makes successive edits fold into one undo step, the step keeping the oldest state.
enum class MergeKey : uint8_t {
	SWING,          ///< The swing amount: a knob turned on and on is one step.
	MIDI_TRANSPOSE, ///< A run of MIDI transposes: one step, its inverse growing to cover the run (ChangeScale).
	ROW_NOTES,      ///< A run of edits of one row's notes: the step keeps the oldest snapshot (scoped by row).
	ROW_SHIFT,      ///< A run of one row's rotations: one inverse, its amount the run's (scoped by row).
	CLIP_SHIFT,     ///< A run of one clip's shifts: one inverse, its amount the run's (scoped by clip).
	NOTE_PARAMS,    ///< A held turn on a set of notes: the step keeps the oldest snapshot (scoped by their rows).
	ROW_PARAMS,     ///< A run of turns on one row's params: the step keeps the oldest state (scoped by the row).
	CLIP_LENGTH, ///< A run of one clip's length turns: the step gathers its states, the oldest kept (scoped by clip).
	RECORDED_NOTES,    ///< A take's recorded notes on one row: exact changes, the newest first (scoped by row).
	CLIP_SECTION,      ///< A run of one clip's section turns: the step keeps the oldest section (scoped by clip).
	CLIP_LAUNCH_STYLE, ///< A run of one clip's launch-style moves: the step keeps the oldest style (scoped by clip).
	BASELINE,          ///< A run of turns on one baseline (Track Link): the step keeps the oldest value (scoped by the
	                   ///< baseline).
	CLIP_VALUE,        ///< A run of turns on one lane's clip value: the step keeps the oldest (scoped by the lane).
	LANE_SHIFT,        ///< A run of one lane's shifts in the automation editor: one inverse holding each shift's
	                   ///< record, the newest first (scoped by the lane).
	RECORD_PAIRS,      ///< Owner records' versions either side of a step's edits (RecordPairs): the step's newest pairs
	                   ///< take in the next edit's, keeping each record's oldest version.
	SETTING_RUN,  ///< A run of writes of one setting (a menu's turns): one step, its pairs the run's (scoped by the
	              ///< run).
	TrackOrder,   ///< A run of one held track's moves through the song's order: one step (scoped by the track).
	PresetRun,    ///< A run of preset steps on one track: one step (scoped by the track the run started from).
	Preview,      ///< A browser's preview: one step (scoped by the preview, edits::PreviewScope).
	KitRowRelink, ///< A run of replacements of one kit row in a step (a scroll through a row's sounds): one relink of
	              ///< its clips' rows, from the row the run started on to the one it ends on.
};

/// @brief A run a plain Edit's writes belong to: a step joins the newest one only while it holds the same run.
struct RunKey {
	MergeKey key;   ///< What kind of run.
	uint64_t scope; ///< Which run of that kind.
	bool operator==(const RunKey&) const = default;
};

/// @brief An Edit that applies and returns its own inverse, as model data.
///
/// The inverse is itself a ReversibleEdit, so undo applies it and keeps the inverse that apply returns, and redo is
/// the same walk the other way. It reads and writes through edits::Context only, never a ModelStack.
class ReversibleEdit {
public:
	ReversibleEdit() = default;
	ReversibleEdit(const ReversibleEdit&) = delete;
	ReversibleEdit& operator=(const ReversibleEdit&) = delete;
	virtual ~ReversibleEdit() = default;

	/// @brief Performs the mutation.
	/// @param ctx The song and project model to mutate.
	/// @return The Edit that undoes this one, made from the state it replaced (empty when there was no room to make
	///         it: the mutation is done, and there is no undo for it); or the error, with nothing changed.
	[[nodiscard]] virtual std::expected<Inverse, Error> apply(Context& ctx) = 0;

	/// @brief What apply() would refuse with in @p ctx as it stands, changing nothing: asked of each record of a step
	/// before the step is undone or redone, so a refused one keeps the step where it was.
	/// @return The refusal, or Error::NONE where apply() goes ahead.
	[[nodiscard]] virtual Error refusal(Context& /*ctx*/) const { return Error::NONE; }
	/// @return Whether apply()'s undo is the versions of the owner records it writes (record_pairs.h), held by the step
	/// beside its inverse: an empty inverse from such an edit is not a failed record.
	[[nodiscard]] virtual bool versioned() const noexcept { return false; }
	/// @return Whether refusal() may refuse: a step none of whose records may is undone with no pre-check.
	[[nodiscard]] virtual bool may_refuse() const noexcept { return false; }
	/// @brief Writes into @p into what apply() leaves in its owner's baselines, an owner @p into lacks taken from
	/// @p from first, so a step's pre-check can judge each record by the baselines the whole step leaves
	/// (Context::step_end), holding only the owners its records touch. The default changes none.
	virtual void end_baselines(const project::Baselines& /*from*/, project::Baselines& /*into*/) const {}
	/// @return Whether apply() frees what another record of its step may need (a route's slot): a step reverts such
	/// records before its others.
	[[nodiscard]] virtual bool frees_slots() const noexcept { return false; }
	/// @return Whether apply() reads what its step's version pairs put back (a track listed again): a step reverts such
	/// records after its others, undo and redo alike.
	[[nodiscard]] virtual bool follows_versions() const noexcept { return false; }
	/// @return Whether apply() puts back what its step's other records read (a replace's tracks, lead_newest_pairs): a
	/// step reverts it before its others, undo and redo alike.
	[[nodiscard]] virtual bool leads_step() const noexcept { return false; }
	/// @return Whether apply() reads the lanes its step's lane record puts back (a length change, whose shortening
	/// would trim them): the step reverts it after its lane record, undo and redo alike, its order among the others
	/// kept.
	[[nodiscard]] virtual bool follows_lane_record() const noexcept { return false; }
	/// @return Whether the lanes it writes are held by its step's lane record, though it is not versioned(): its
	/// inverse restores every record it writes but its lanes (an audio clip's length and markers, which it sets back
	/// itself).
	[[nodiscard]] virtual bool keeps_lanes() const noexcept { return false; }
	/// @return Whether it is its step's lane record (RecordPairs::set_lanes).
	[[nodiscard]] virtual bool is_lane_record() const noexcept { return false; }

	/// @return The bytes this Edit holds, itself included, for the undo budget.
	[[nodiscard]] virtual std::size_t memory_bytes() const noexcept = 0;
	/// @brief Puts back, ahead of an undo's records, what of the state this inverse restores the views draw on the way
	///        to the step (Consequence::revert_early). Nothing by default.
	virtual void revert_early(::Song& /*song*/) const {}

	/// @return The key shared by edits that merge into one undo step, or nullopt for an edit that never merges.
	[[nodiscard]] virtual std::optional<MergeKey> merge_key() const noexcept { return std::nullopt; }
	/// @brief Takes in @p newer, the inverse of a later edit of this one's merge key in the same step, so that this one
	///        alone still undoes both. The default keeps this one as it is: its state is the oldest, all undo needs.
	/// @return False when there was no room: the step can then no longer undo exactly.
	[[nodiscard]] virtual bool absorb(ReversibleEdit& /*newer*/) { return true; }
	/// @return What the merge key is scoped to (a row or a clip, packed): edits merge only with the same key and scope.
	[[nodiscard]] virtual uint64_t merge_scope() const noexcept { return 0; }
	/// @return Whether @p other, of this one's merge key and scope, edits what this one does: a scope packing an
	/// address into 64 bits may share it with another address, which must not merge.
	[[nodiscard]] virtual bool same_target(const ReversibleEdit& /*other*/) const noexcept { return true; }
	/// @brief A preset save moved the baselines of @p set's owner from @p before to @p after and kept @p set's values:
	///        the offsets this edit holds of @p set take the same difference, so applying it gives back the values it
	///        held. The default holds none.
	virtual void keep_values(const project::OwnerKey& /*set*/, const project::DocBaselines& /*before*/,
	                         const project::DocBaselines& /*after*/) {}
	/// @brief A preset save moved @p owner's baselines from @p before to @p after, once per owner whatever sets it
	/// kept:
	///        the baselines this edit holds of @p owner take the same difference, so applying it moves values by what
	///        it did. The default holds none.
	virtual void keep_baselines(const project::OwnerId& /*owner*/, const project::DocBaselines& /*before*/,
	                            const project::DocBaselines& /*after*/) {}
};

/// @brief Makes an inverse in SDRAM.
/// @return The inverse, or an empty Inverse when there is no room for it or for what it holds.
template <std::derived_from<ReversibleEdit> T, class... Args>
[[nodiscard]] Inverse make_inverse(Args&&... args) {
	static_assert(alignof(T) <= 16, "alloc_sdram aligns to 16");
	void* memory = deluge::memory::alloc_sdram(sizeof(T));
	if (memory == nullptr) {
		return Inverse{};
	}
	try {
		return Inverse{new (memory) T(std::forward<Args>(args)...)};
	} catch (deluge::exception&) {
		deluge::memory::dealloc(memory); // no room for what it holds: no inverse, as with no room for itself
		return Inverse{};
	}
}

/// @brief The dispatch point for a ReversibleEdit: applies it and records its inverse in an undo step.
///
/// The edit runs in the same frame as the legacy apply(): inside a LaneOperation, after commitRecording. When
/// @p step already holds an inverse with the edit's merge key, the new inverse is dropped, so the step keeps the
/// oldest state and undo returns to it. An inverse that cannot be recorded (none was made, or there is no room for
/// its record) breaks the undo history, @p step with it, which is dropped at the next safe point: a step missing a
/// record would undo into a state that never existed. A recorded inverse counts against the undo budget, which may
/// drop older steps, never the newest.
///
/// This form records into a step the caller already holds open, beside its own records. A take being recorded can
/// open a step of its own when its values are committed, so a gesture that records only this edit opens its step
/// through the StepOpening form, after the commit.
/// @param ctx  The song and project model to mutate.
/// @param edit The Edit to apply.
/// @param step The open undo step to record into, or null when none is open (the edit is then not undoable).
/// @return The edit's error, with nothing changed; or Error::NONE.
[[nodiscard]] Error apply(Context& ctx, ReversibleEdit& edit, Action* step);

/// @brief apply(Context&, ReversibleEdit&, Action*) for a versioned @p edit of the run @p run: the pairs it records
///        hold the run, so a later edit of the run joins @p step (holds_run).
[[nodiscard]] Error apply(Context& ctx, ReversibleEdit& edit, Action* step, const RunKey& run);

/// @brief The pairs @p step recorded last (the newest record, when it is record pairs) revert before the step's other
///        records, undo and redo alike: they put back the tracks those records read (edits::replace_track's).
void lead_newest_pairs(Action& step);

/// @return The inverse in @p step that edits keyed @p key and scoped @p scope merge into (a run's oldest), or null.
[[nodiscard]] ReversibleEdit* run_in_step(const Action& step, MergeKey key, uint64_t scope);

/// @brief Records @p inverse, of a change already made (the render's, at the commit), into @p step as an Edit's is:
///        merged into its run when its key and scope match one there, else added. An empty inverse, or no room,
///        breaks the history.
void record_inverse(Action& step, Inverse inverse);

/// @brief Makes @p step's lane record (RecordPairs::set_lanes) where it holds none that lane pairs fold into, so the
///        records added after it stand newer: their undo runs first, the lanes' after (a lane put back onto the cable
///        its set's pair brought back).
void hold_lane_record(Action& step, ::Song& song);

/// @brief Records @p captured, the versions owner records held either side of a change already made (a recording's
///        commit), into @p step: taken in by the step's newest record pairs when they are its newest record, else
///        added, holding the kit rows they name in @p song. No room breaks the history.
void record_pairs(Action& step, ::Song& song, project::CapturedVersions captured,
                  std::optional<RunKey> run = std::nullopt);

/// @brief Folds @p captured, the versions owner records held either side of an edit made with no step of its own (a
///        write no gesture made: a menu's setup, a take's name, the render's queued table writes), into the newest
///        step, so the history holds every edit of a captured record and no held step finds its record changed behind
///        it. The redo history ends, as any edit's does, with no step or with one. With no step, nothing holds the
///        records.
void fold_into_newest(::Song& song, project::CapturedVersions captured);

/// @brief [interaction] The history settled (an edit recorded, a fold, an undo or a redo done): the drums the
///        hibernation keeps are retired, the records of those whose rows a step names staying for its undo to rebuild
///        them. Nothing while an edit's capture, an undo or a preview is still open: its step may yet hold them.
void settle_kept_drums(::Song& song);

/// @brief Lands the mapping table writes the render queued for @p song (`bridge::applyPendingMappingOps`), which no
///        gesture made: in a frame of their own as edits, folded into the newest step, unless a frame is open (they are
///        part of its edit) or a lane write scope says how the history holds them.
/// @return What applyPendingMappingOps returns: whether a deferred reconcile is owed.
bool land_render_mapping_writes(::Song& song, bridge::OverflowReconcile reconcile = bridge::OverflowReconcile::NOW);

/// @brief The undo step a gesture's edit records into: what ActionLogger::getNewAction() is asked for.
struct StepOpening {
	ActionType type;         ///< The step's type.
	ActionAddition addition; ///< Whether the edit may join the newest step of that type.
	/// When no step can open (a menu is up, the arrangement records), break the history rather than leave the edit
	/// with no undo while older steps stay: for an edit after which older steps would undo onto the wrong things.
	bool break_history_without_step = false;
	/// Join the newest step of this type only when it already holds this edit's run (its merge key and scope); else
	/// close it and open another: a run of turns on one row or clip is one step, another row's or clip's its own.
	bool join_same_scope_only = false;
	/// Refuse the edit, with nothing changed, when no step can open (a menu is up, the arrangement records, no room): a
	/// gesture that was never made without its undo.
	bool require_step = false;
	/// The edit is a menu's (made with the menu up): its step opens though a menu is up, as a legacy menu edit's does
	/// not.
	bool from_menu = false;
	/// What the step belongs to: with it, the step is the owner's (ActionLogger::step_for()), and @ref addition and
	/// @ref join_same_scope_only do not apply.
	std::optional<StepOwner> owner;
	/// The run the edit belongs to (a plain Edit's, or a versioned ReversibleEdit's): with @ref join_same_scope_only,
	/// the edit joins the newest step only when it holds this run.
	std::optional<RunKey> run;
};

/// @return Whether @p step holds the record pairs of run @p run.
[[nodiscard]] bool holds_run(const Action& step, const RunKey& run);

/// @brief As apply(Context&, ReversibleEdit&, Action*), opening the step after the take's values are committed.
/// @param opening The step to open, or join (no step opens outside a root view: the edit is then not undoable).
/// @param step    Set to the step the edit recorded into (null when none opened), for a gesture's later edits.
/// @return The edit's error, with nothing changed; or Error::NONE.
[[nodiscard]] Error apply(Context& ctx, ReversibleEdit& edit, StepOpening opening, Action** step = nullptr);

/// @brief Applies @p edit, a forward write, in the step @p opening opens or joins, holding as its undo the versions of
/// every captured record it replaced. With no step it applies unrecorded, as apply(ctx, edit) does. A step opened
/// for it that it left empty (it changed nothing) is dropped.
/// @param opening The step to open, or join; its @ref StepOpening::run names the run the edit belongs to.
/// @param step    Set to the step the edit recorded into (null when none opened).
/// @return The edit's error, with nothing changed; or Error::NONE.
[[nodiscard]] Error apply(Context& ctx, Edit& edit, StepOpening opening, Action** step = nullptr);

} // namespace deluge::edits
