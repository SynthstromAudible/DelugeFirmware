#pragma once
/// @file
/// @brief The instrument clip scene's own state: what no other part of the UI holds. The presses, auditions, selected
///        row, its blink and the remembered targets are the note-edit session's; scroll, zoom and follow are the
///        scene's `timeline::TimelineState`.

#include <cstdint>

namespace deluge::ui::scenes::instrument_clip {

/// @brief What the instrument clip scene holds of its own between events.
struct InstrumentClipState {
	/// SESSION is held: the sidebar shows the session macros.
	bool session_held = false;
};

} // namespace deluge::ui::scenes::instrument_clip
