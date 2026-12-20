#pragma once

/// @file
/// @brief Playback's start and stop as edges, from the transport's playing flag read on each `Dirty::PlaybackState`
///        (every start and stop raises it).

import std;

namespace deluge::ui::scenes::services {

enum class PlaybackEdge : uint8_t { Began, Ended };

/// @brief Remembers whether playback ran at the last look.
class PlaybackEdges {
public:
	/// @return The edge since the last look, if any.
	[[nodiscard]] std::optional<PlaybackEdge> observe(bool playing) {
		if (playing == playing_) {
			return std::nullopt;
		}
		playing_ = playing;
		return playing ? PlaybackEdge::Began : PlaybackEdge::Ended;
	}

private:
	bool playing_ = false;
};

} // namespace deluge::ui::scenes::services
