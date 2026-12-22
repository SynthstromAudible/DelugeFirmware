#pragma once

// Making a song current as the firmware's swaps do: the render reads only what is published, so a test that hands it a
// song publishes that song's snapshot and track table with it.

#include "libdeluge/system.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/topology/topology_publication.h"
#include "modulation/params/lane_publication.h"
#include "playback/playback_handler.h"

class Song;
extern Song* currentSong;

namespace deluge::test {

/// @brief Makes @p song the current song as a swap does: its lanes published, its records refreshed and its snapshot
///        and table published first, then the song and its publications handed to the render together.
/// @param song The song to make current, or nullptr for none.
inline void make_current(Song* song) {
	if (song == currentSong) {
		return;
	}
	if (song != nullptr) {
		(void)modulation::publishSongLanes(*song);
		(void)bridge::publish_incoming(*song);
	}
	AudioExcludedSection section; // the render's song and its snapshot change together
	currentSong = song;
	if (song != nullptr) {
		model::promote_incoming(*song);
		playbackHandler.adopt_clock(*song);
	}
}

} // namespace deluge::test
