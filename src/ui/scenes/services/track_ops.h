#pragma once

/// @file
/// @brief What a held clip's type buttons and SELECT, and the grid's colour turn, ask of its track, shared by the
///        root scenes that hold clips: a type button changes the track's type, with LOAD held a synth or kit button
///        opens the preset browser instead, SELECT steps the preset. The model's side is `bind::TrackEdits`.

#include "project/clip_address.h"
#include "project/track_kind.h"
#include "ui/scenes/bind/ports/ports.h"

#include <cstdint>

namespace deluge::ui::scenes::services {

/// @brief A held clip's track operations over `bind::TrackEdits`.
class TrackOps {
public:
	void set_ports(const bind::Ports* ports) { ports_ = ports; }

	/// @brief A type button pressed with @p held held: LOAD held with SYNTH or KIT opens the preset browser,
	///        anything else changes the track's type.
	void type_button(project::ClipAddress held, project::TrackKind kind, bool load_held);
	/// @brief SELECT turned with @p held held: its track's next or previous preset.
	/// @return Whether a port took it.
	bool select_turn(project::ClipAddress held, int8_t offset);
	/// @brief The grid's vertical turn with a track's clip held: the track's colour.
	void colour_turn(uint32_t output_id, int8_t offset, bool fine);

private:
	const bind::Ports* ports_ = nullptr;
	[[nodiscard]] bind::TrackEdits* edits() const { return ports_ != nullptr ? ports_->track_edits : nullptr; }
};

} // namespace deluge::ui::scenes::services
