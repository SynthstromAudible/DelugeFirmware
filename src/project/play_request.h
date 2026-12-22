#pragma once

/// @file
/// @brief What the UI tells playback about a start: what its root shows, and what a PLAY asks for.

import std.compat;

namespace deluge::project {

/// @brief What a start plays, by the root the UI shows.
enum class PlayFrom : uint8_t {
	/// The session; the arrangement when the song's last clip was entered from it.
	Session,
	/// The arrangement.
	Arrangement,
	/// The current clip's screen: the arrangement when the clip lives only there or was entered from it, started at the
	/// instance it was entered at; else the session.
	CurrentClip,
};

/// @brief The UI's root as a start reads it. The UI sends it whenever its root changes; a start with no UI (an external
///        clock's, the engine's own restarts) plays what it names.
struct PlayTarget {
	/// What a start plays.
	PlayFrom from = PlayFrom::Session;
	/// The root shows the arrangement's timeline: the arranger, its automation view, or the performance view entered
	/// from it. A start from the screen starts at the arrangement's scroll, which a start does while RECORD is armed
	/// or the arranger follows the play cursor; the restart shortcut or a held arranger pad switches a playing session
	/// into the arrangement.
	bool arrangement_screen = false;

	friend bool operator==(const PlayTarget&, const PlayTarget&) = default;
};

/// @brief What a PLAY asks for, filled by its sender: the UI from what is held and open; the engine's own starts take
///        the defaults.
struct PlayRequest {
	/// The restart shortcut is held (X, or CROSS SCREEN with the accessibility shortcuts): a stopped start goes the
	/// other way between the screen's scroll and the beginning; a playing one restarts, or switches into the
	/// arrangement.
	bool restart_shortcut = false;
	/// The arrangement position of the arranger's held pad, in ticks: a start begins there, and a playing session
	/// switches into the arrangement there. Read only while the root shows the arrangement.
	std::optional<int32_t> held_pos;
	/// A count-in may begin: the UI's root is idle (no UI over it, no UI mode but the horizontal encoder's hold).
	bool allow_count_in = true;
};

} // namespace deluge::project
