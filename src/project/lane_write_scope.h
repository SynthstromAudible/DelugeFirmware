#pragma once

import std.compat;

namespace deluge::project {

/// @brief How the history holds a write of a lane's nodes made inside a LaneWriteScope.
enum class LaneWrite : uint8_t {
	Edit,            ///< an Edit applied into an undo step: its record holds the write
	Undo,            ///< an undo step's records reverting or reapplying what they hold
	RecordingCommit, ///< a recording's values landing, recorded by the take's own step
	Load,            ///< a song, preset or clipboard being read: no history holds it
	Fresh,           ///< a lane nothing else holds yet (a clone, a copy being built)
	Unrecorded,      ///< a user edit no step can hold: the history no longer matches the lanes, and is cleared
	Runtime,         ///< a value the instrument sets as it plays (a setup default, a stop's reset, a base the render
	                 ///< asked for): no step holds it and the history stays; one that moves nodes leaves an older
	                 ///< record of that lane refused
};

/// @brief Says, for as long as it lives, how the history holds the lane writes made inside it. Scopes nest, each tier's
/// apart from the other's (set_render_tier_query()); the innermost of the calling tier's says. A write made in none is
/// counted (unscoped_lane_writes()) and is a bug in the caller.
class LaneWriteScope {
public:
	explicit LaneWriteScope(LaneWrite kind) noexcept;
	~LaneWriteScope();
	LaneWriteScope(const LaneWriteScope&) = delete;
	LaneWriteScope& operator=(const LaneWriteScope&) = delete;
	LaneWriteScope(LaneWriteScope&&) = delete;
	LaneWriteScope& operator=(LaneWriteScope&&) = delete;

private:
	LaneWrite kind_;
	bool wrote_{false};
	LaneWriteScope** stack_; ///< its tier's innermost scope, which it is while it lives
	LaneWriteScope* outer_;

	friend void note_lane_write() noexcept;
	friend std::optional<LaneWrite> current_lane_write() noexcept;
};

/// @brief A LaneWriteScope of its kind only where no scope is open. An entry point reached both from inside a scope
/// (an Edit, an undo, a load) and from none says how the history holds its writes for the latter alone: the scope
/// already open keeps saying it for the former.
class DefaultWriteScope {
public:
	explicit DefaultWriteScope(LaneWrite kind) noexcept;
	~DefaultWriteScope() = default;
	DefaultWriteScope(const DefaultWriteScope&) = delete;
	DefaultWriteScope& operator=(const DefaultWriteScope&) = delete;
	DefaultWriteScope(DefaultWriteScope&&) = delete;
	DefaultWriteScope& operator=(DefaultWriteScope&&) = delete;

private:
	std::optional<LaneWriteScope> scope_;
};

/// @return The calling tier's innermost scope's kind, or nullopt outside every scope of its.
[[nodiscard]] std::optional<LaneWrite> current_lane_write() noexcept;

/// @return How many lane writes were made in no scope (off the render tier) since the last reset.
[[nodiscard]] uint32_t unscoped_lane_writes() noexcept;
/// @brief Zeroes unscoped_lane_writes().
void reset_unscoped_lane_writes() noexcept;

/// @brief Note a write of an owner record (record_store.h): counted when made in no scope off the render tier. An
/// Unrecorded record write runs no hook: the history keeps its steps.
void note_record_write() noexcept;
/// @return How many owner-record writes were made in no scope (off the render tier) since the last reset.
[[nodiscard]] uint32_t unscoped_record_writes() noexcept;
/// @brief Zeroes unscoped_record_writes().
void reset_unscoped_record_writes() noexcept;
/// @brief What runs on each owner-record write made in no scope, after it is counted. Null runs nothing.
void set_unscoped_record_write_hook(void (*hook)()) noexcept;

/// @brief Note a write of a captured record made while no capture frame notes it: counted when it is a recorded write
/// (LaneWrite::Edit or LaneWrite::RecordingCommit) off the render tier. Such a write is an edit no step holds, which a
/// held step's undo would then refuse; every edit is applied with a step (edits::apply with an opening) or folded into
/// the newest one.
void note_unheld_record_edit() noexcept;
/// @return How many unheld record edits were made since the last reset.
[[nodiscard]] uint32_t unheld_record_edits() noexcept;
/// @brief Zeroes unheld_record_edits().
void reset_unheld_record_edits() noexcept;
/// @brief What runs on each unheld record edit, after it is counted. Null runs nothing.
void set_unheld_record_edit_hook(void (*hook)()) noexcept;

/// @brief What runs on the first lane write inside each LaneWrite::Unrecorded scope (the shell clears the undo
/// history). Null runs nothing.
void set_unrecorded_write_hook(void (*hook)()) noexcept;

/// @brief What runs on each lane write made in no scope, after it is counted: a host names the caller with it. Null
/// runs nothing.
void set_unscoped_write_hook(void (*hook)()) noexcept;

/// @brief How the check tells the render tier, whose writes go to its own working copies and are not the history's:
/// a query returning true on that tier. Null means every write is the interaction tier's.
void set_render_tier_query(bool (*on_render_tier)()) noexcept;
/// @return Whether the caller is on the render tier, by the installed query (false with none).
[[nodiscard]] bool on_render_tier() noexcept;

} // namespace deluge::project
