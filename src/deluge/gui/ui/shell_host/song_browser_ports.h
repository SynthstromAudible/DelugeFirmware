#pragma once

/// @file
/// @brief The host's song-browser ports: the song loader, the song saver and the song preview reader, each over the
///        legacy machine that does the work.

import std.compat;

namespace deluge::ui::scenes::bind {
class SongLoad;
class SongPreview;
class SongSave;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief The host's SongLoad: the song browser's loads, through `songLoader`.
[[nodiscard]] deluge::ui::scenes::bind::SongLoad& song_load();

/// @brief The host's SongSave: the save browser's saves, through `songSaver`.
[[nodiscard]] deluge::ui::scenes::bind::SongSave& song_save();

/// @brief The host's SongPreview: a song file's preview pads, read through the prefix channel.
[[nodiscard]] deluge::ui::scenes::bind::SongPreview& song_preview();

/// @brief How long a song preview's read may go unanswered before it gives up with `Error::SD_CARD`: the channel stall
///        bound scaled to a reader re-asked about every 15 ms.
inline constexpr uint64_t kSongPreviewStallUs = 9'000'000;

} // namespace deluge::gui::shell_host
