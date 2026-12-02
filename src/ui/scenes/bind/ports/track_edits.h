#pragma once

/// @file
/// @brief What a held clip's type buttons, SELECT and the grid's colour turn do to its track: change the track's type
///        (a synth or kit acquiring its preset first), open the preset browser on it, step its preset, move its
///        colour.

#include "project/clip_address.h"
#include "project/track_kind.h"
#include "ui/scenes/bind/ports/session_edits.h"

#include <cstdint>
#include <expected>

namespace deluge::ui::scenes::bind {

/// @brief The session's track edits. The app runs them on the song; a spec records them.
class TrackEdits {
public:
	virtual ~TrackEdits() = default;
	/// @brief @p clip's track becomes @p kind (a kit only from or to an empty clip; never an audio clip's).
	virtual std::expected<void, EditRefusal> change_type(project::ClipAddress clip, project::TrackKind kind) = 0;
	/// @brief The preset browser opened on @p clip's track for @p kind (LOAD held with a type button).
	virtual void open_preset_browser(project::ClipAddress clip, project::TrackKind kind) = 0;
	/// @brief @p clip's track stepped @p offset presets (an audio clip steps its monitoring mode).
	virtual void navigate_preset(project::ClipAddress clip, int8_t offset) = 0;
	/// @brief Track @p output_id's colour moved @p offset steps: a hue step each (@p fine, Y_ENC held), or an eighth
	///        of the wheel each.
	virtual void shift_track_colour(uint32_t output_id, int8_t offset, bool fine) = 0;
};

} // namespace deluge::ui::scenes::bind
