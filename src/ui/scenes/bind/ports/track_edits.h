#pragma once

/// @file
/// @brief What a held clip's type buttons, SELECT and the grid's colour turn do to its track: change the track's type
///        (a synth or kit acquiring its preset first), open the preset browser on it, step its preset, move its
///        colour. And the same by the track's id, with a new track, an audio conversion, a move in the song's order
///        and a deletion, as a held arrangement row does them.

#include "project/clip_address.h"
#include "project/topology/ids.h"
#include "project/track_kind.h"
#include "ui/scenes/bind/ports/session_edits.h"

import std.compat;

namespace deluge::ui::scenes::bind {

/// @brief The session's track edits. The app runs them on the song; a spec records them.
class TrackEdits {
public:
	virtual ~TrackEdits() = default;
	/// @brief @p clip's track becomes @p kind (a kit only from or to an empty clip; never an audio clip's).
	/// @return Done, `Pending`, or why not: `RecordingToArrangement`, `CantConvertType` (an audio clip), `NotEmpty`,
	///         `NoUnusedChannels`, `NothingThere`.
	virtual std::expected<void, EditRefusal> change_type(project::ClipAddress clip, project::TrackKind kind) = 0;
	/// @brief The preset browser opened on @p clip's track for @p kind (LOAD held with a type button).
	virtual void open_preset_browser(project::ClipAddress clip, project::TrackKind kind) = 0;
	/// @brief @p clip's track stepped @p offset presets (an audio clip steps its monitoring mode).
	/// @return Done (or a preset being acquired), or why not: `RecordingToArrangement`.
	virtual std::expected<void, EditRefusal> navigate_preset(project::ClipAddress clip, int8_t offset) = 0;
	/// @brief Track @p output_id's colour moved @p offset steps: a hue step each (@p fine, Y_ENC held), or an eighth
	///        of the wheel each.
	virtual void shift_track_colour(uint32_t output_id, int8_t offset, bool fine) = 0;

	/// @brief A new synth track at @p place in the song's track order, its preset acquired first: `Pending`; the
	///        acquirer's completion makes it.
	/// @param place 0 puts it first in the song's order (the bottom of the arrangement), the song's track count last;
	///        between, the tracks from @p place on move up one.
	/// @return `Pending`, or `NothingThere` for a place outside the song's order.
	virtual std::expected<void, EditRefusal> create_track(int32_t place) = 0;
	/// @brief @p track becomes @p kind (a kit only from or to an empty track; never an audio track's).
	/// @return Done (a MIDI or CV track, or the kind it already is), `Pending` (a synth or kit acquiring its preset),
	///         or why not: `CantConvertType` (an audio track, or @p kind audio), `NotEmpty` (a kit to or from a track
	///         with notes), `NothingThere` (no such track).
	virtual std::expected<void, EditRefusal> change_track_type(project::TrackId track, project::TrackKind kind) = 0;
	/// @brief The preset browser opened on @p track for @p kind (LOAD held with a type button), the undo history
	///        wiped. Nothing for a @p kind with no presets.
	/// @return Opened, or why not: `CantConvertType` (an audio track), `NotEmpty` (a kit to or from a track with
	///         notes), `NothingThere`.
	virtual std::expected<void, EditRefusal> open_track_preset_browser(project::TrackId track,
	                                                                   project::TrackKind kind) = 0;
	/// @brief @p track stepped @p offset presets: a synth or kit acquires the next, a MIDI or CV track re-channels,
	///        an audio track steps its monitoring mode.
	virtual void step_track_preset(project::TrackId track, int8_t offset) = 0;
	/// @brief An empty instrument track replaced by an audio track, the undo history wiped.
	/// @return Done, or why not: `InstrumentHasClips` (arrangement instances, or more than its one session clip),
	///         `NotEmpty` (its clip has notes), `InsufficientRam`, `NothingThere` (no such track, or already audio).
	virtual std::expected<void, EditRefusal> convert_track_to_audio(project::TrackId track) = 0;
	/// @brief @p track moved one place in the song's order: @p direction +1 swaps it with the next track in the
	///        song's order (up the screen), -1 with the previous (down), as the vertical encoder turns it. The moves
	///        of one hold are one undo step (end_track_moves()).
	/// @return Whether it moved: not past either end, nor for a @p direction other than +1 or -1.
	virtual bool move_track(project::TrackId track, int8_t direction) = 0;
	/// @brief The arrangement scrolled as far as @p track's moves took it: their step keeps the scroll, so a redo
	///        scrolls as the turns did.
	virtual void track_moves_scrolled(project::TrackId track) = 0;
	/// @brief The held @p track let go: its moves' step closes, so the next hold's moves are a step of their own.
	virtual void end_track_moves(project::TrackId track) = 0;
	/// @brief @p track deleted, the undo history wiped, as deleting a track wipes it.
	/// @return Done, or why not: `FinalClip` (the song's last track), `InstrumentHasClips` (a clip on it in the
	///         arrangement), `TrackHasSessionClips` (a clip of it in the session), `NothingThere`.
	virtual std::expected<void, EditRefusal> delete_track(project::TrackId track) = 0;
};

} // namespace deluge::ui::scenes::bind
