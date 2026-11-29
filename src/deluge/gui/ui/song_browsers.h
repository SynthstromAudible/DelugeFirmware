#pragma once

/// @file
/// @brief The song browsers, as the views and the root scenes open them: the song load browser and the save browser.
///        Each is a scene, opened through the guest.

#include <cstdint>

namespace deluge::gui::ui {

/// @brief A song browser.
enum class SongBrowser : uint8_t {
	Load, ///< "LOAD SONG": choose a song and load it.
	Save, ///< "SAVE SONG": choose a folder and a name, and save the song.
};

/// @brief Open @p browser with the app's ports: over the open guest, or in a new guest over the view.
/// @return Whether it is open.
bool openSongBrowser(SongBrowser browser);

/// @return Whether the song load browser is up: what makes the loader's `isLoadingSong` true with no load in flight.
[[nodiscard]] bool songLoadBrowserIsUp();

} // namespace deluge::gui::ui
