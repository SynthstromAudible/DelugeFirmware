#pragma once

/// @file
/// @brief What began with a take, as facts on its undo step: a take, an overdub, playback. They are not undone as
///        data (launch and transport state are runtime state); on undo and redo the step hands each to the take
///        handler the app installs, which does what the session and playback make of it.

#include "project/topology/ids.h"

import std.compat;

class Song;

namespace deluge::edits {

/// @brief A clip's take began: undo aborts it and turns the clip off, redo turns it on again.
struct TakeBegan {
	project::ClipId clip;
};

/// @brief A pending overdub began recording: undo stops and disarms it, redo turns it on again if it was on.
struct OverdubBegan {
	project::ClipId clip;
	bool was_on = false; ///< Whether the overdub was on when undone, noted by the undo for the redo.
};

/// @brief A tempoless take started playback: undo stops it, redo starts it again.
struct PlaybackBegan {};

/// @brief One fact a step holds.
using TakeFact = std::variant<TakeBegan, OverdubBegan, PlaybackBegan>;

/// @brief What the session and playback do about a step's facts on undo and redo.
class TakeHandler {
public:
	virtual ~TakeHandler() = default;
	/// @brief @p fact's undo in @p song. It may note what the redo reads (OverdubBegan::was_on).
	virtual void undo(::Song& song, TakeFact& fact) = 0;
	/// @brief @p fact's redo in @p song.
	virtual void redo(::Song& song, TakeFact& fact) = 0;
};

/// @brief Installs @p handler as the one steps hand their facts to; null uninstalls it.
void set_take_handler(TakeHandler* handler) noexcept;

/// @return The installed handler, or null.
[[nodiscard]] TakeHandler* take_handler() noexcept;

} // namespace deluge::edits
