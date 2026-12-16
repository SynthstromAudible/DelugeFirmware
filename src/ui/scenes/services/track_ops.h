#pragma once

/// @file
/// @brief What a held clip's or a held track's type buttons and SELECT, and the grid's colour turn, ask of the track,
///        shared by the root scenes that hold clips or tracks: a type button changes the track's type, with LOAD held a
///        synth or kit button opens the preset browser instead, SELECT steps the preset. The model's side is
///        `bind::TrackEdits`.

#include "project/clip_address.h"
#include "project/topology/ids.h"
#include "project/track_kind.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/bind/ports/session_edits.h"
#include "ui/scenes/bind/ports/track_edits.h"

#include <cstdint>
#include <optional>

namespace deluge::ui::scenes::services {

/// @brief A held clip's or a held track's operations over `bind::TrackEdits`.
class TrackOps {
public:
	void set_ports(const bind::Ports* ports) { ports_ = ports; }

	/// @brief A type button pressed with @p held held: LOAD held with SYNTH or KIT opens the preset browser,
	///        anything else changes the track's type.
	void type_button(project::ClipAddress held, project::TrackKind kind, bool load_held);
	/// @brief SELECT turned with @p held held: its track's next or previous preset.
	/// @return Whether a port took it.
	bool select_turn(project::ClipAddress held, int8_t offset);
	/// @brief A type button pressed with @p track held: LOAD held with SYNTH or KIT opens the preset browser, anything
	///        else changes the track's type. A synth or kit still acquiring its preset is no refusal.
	/// @return Why the type change was refused (a kit to or from a track with notes, an audio track), for the caller
	///         to show; none when it changed, is under way, or the browser opened.
	std::optional<bind::EditRefusal> type_button(project::TrackId track, project::TrackKind kind, bool load_held);
	/// @brief SELECT turned with @p track held: its next or previous preset (an audio track's monitoring mode).
	/// @return Whether a port took it.
	bool select_turn(project::TrackId track, int8_t offset);
	/// @brief The grid's vertical turn with a track's clip held: the track's colour.
	void colour_turn(uint32_t output_id, int8_t offset, bool fine);

private:
	const bind::Ports* ports_ = nullptr;
	[[nodiscard]] bind::TrackEdits* edits() const { return ports_ != nullptr ? ports_->track_edits : nullptr; }
};

} // namespace deluge::ui::scenes::services
