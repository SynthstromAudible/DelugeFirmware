#pragma once

/// @file
/// @brief The arrangement's edits, by track and instance id: an instance added, removed, resized, moved, pointed at
///        another clip, given a clip of its own or moved into the session; time inserted or deleted; the arrangement
///        cleared.

#include "project/clip_address.h"
#include "project/topology/ids.h"
#include "ui/scenes/bind/ports/error_code.h"
#include "ui/scenes/bind/ports/session_edits.h"

import std.compat;

namespace deluge::ui::scenes::bind {

/// @brief Where an instance starts: its track and its position.
struct InstancePlace {
	project::TrackId track{};
	int32_t pos = 0; ///< ticks
	bool operator==(const InstancePlace&) const = default;
};

/// @brief Why an instance edit was refused, and the error it ran into (the arranger shows it).
struct InstanceRefusal {
	EditRefusal why = EditRefusal::NothingThere;
	std::optional<ErrorCode> error;
	// Implicit: a plain refusal is an instance refusal with no error.
	// NOLINTNEXTLINE(cppcoreguidelines-explicit-constructor,misc-explicit-constructor)
	constexpr InstanceRefusal(EditRefusal why, std::optional<ErrorCode> error = std::nullopt)
	    : why{why}, error{error} {}
	bool operator==(const InstanceRefusal&) const = default;
};

/// @brief The arrangement's edits, by id. Each is one undo step as `main` files it (a hold's drag and resize extend
///        their open step). A refusal names why, and the arranger says it where `main` says one; one `main` takes
///        silently says nothing.
class ArrangementEdits {
public:
	virtual ~ArrangementEdits() = default;
	/// @brief An instance of @p clip (none: an empty instance) at @p at, @p length ticks, cut short of the next.
	virtual std::expected<project::InstanceId, InstanceRefusal>
	add_instance(InstancePlace at, std::optional<project::ClipId> clip, int32_t length) = 0;
	/// @brief The instance removed, its arrangement-only clip with it when no other instance plays it.
	virtual std::expected<void, EditRefusal> remove_instance(project::TrackId track, project::InstanceId id) = 0;
	/// @brief The instance's length set to @p length ticks, a lengthening cut short of the next instance and the
	///        arrangement's limit; a lengthening that the next instance leaves no room for changes nothing.
	virtual std::expected<void, EditRefusal> resize_instance(project::TrackId track, project::InstanceId id,
	                                                         int32_t length) = 0;
	/// @brief The instance moved to @p to: another track only from audio track to audio track; refused where it would
	///        overlap (`Overlaps`), which the drag shows by blinking, not by a popup.
	virtual std::expected<void, EditRefusal> move_instance(project::TrackId track, project::InstanceId id,
	                                                       InstancePlace to) = 0;
	/// @brief The instance plays @p clip (none: empty), with the length that clip gives it (the section cycle); an
	///        instance made empty keeps its length, cut short of the next instance.
	virtual std::expected<void, EditRefusal> set_instance_clip(project::TrackId track, project::InstanceId id,
	                                                           std::optional<project::ClipId> clip) = 0;
	/// @brief The instance plays a unique arrangement-only clone of its clip (SHIFT + press).
	virtual std::expected<project::ClipId, InstanceRefusal> clone_to_white(project::TrackId track,
	                                                                       project::InstanceId id) = 0;
	/// @brief An empty instance given a new arrangement-only clip of its length, before it is entered.
	virtual std::expected<project::ClipId, InstanceRefusal> give_clip(project::TrackId track,
	                                                                  project::InstanceId id) = 0;
	/// @brief The instance's clip in the session, the rows layout scrolled to show it on the arranger's row @p row: an
	///        arrangement-only clip moved in at that row (the session's ends clamp it), in the lowest section where its
	///        track has no session clip; a session clip only scrolled to; an empty instance refused (`EmptyInstance`).
	virtual std::expected<project::ClipAddress, InstanceRefusal>
	move_to_session(project::TrackId track, project::InstanceId id, uint8_t row) = 0;
	/// @brief Time inserted (@p amount > 0) or deleted at @p from, over every track's instances and the song's
	///        automation; an insert that would carry the arrangement past its limit is refused silently
	///        (`BreachesMaxLength`), nothing changed.
	virtual std::expected<void, EditRefusal> shift_time(int32_t from, int32_t amount) = 0;
	/// @brief Every track's instances removed, their arrangement-only clips with them.
	virtual void clear_arrangement() = 0;
	/// @brief The instance a pad holds: its clip the song's current clip and the knobs on it; for an empty instance the
	///        knobs on nothing.
	virtual void focus_instance(project::TrackId track, project::InstanceId id) = 0;
	/// @brief The hold over: the step its resize, drag and section cycle filed into is closed, so the next edit files
	///        its own.
	virtual void end_hold() = 0;
};

} // namespace deluge::ui::scenes::bind
