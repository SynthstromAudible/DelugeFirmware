#pragma once

/// @file
/// @brief The song saver's test seam: a save answered without writing anything, for specs that check what a caller of
///        the saver does with each answer (the song-browser ports' outcome mapping, the frozen save cases).
///
/// With nothing installed every save runs as it always does.

#include "definitions_cxx.hpp"

#include <cstdint>
#include <optional>
#include <string_view>

namespace deluge::gui::load::seams {

/// @brief What a recorded song save answers.
enum class SongSaveAnswer : uint8_t {
	Saved,  ///< the machine wrote the song: the browser closes
	Exists, ///< the name is taken: the browser asks to overwrite
	Failed, ///< the write failed: the browser shows the error and stays
};

/// @brief The saver's hand-off; null runs the real save.
struct SongBrowserCalls {
	/// `SongSaver::beginSave`, after the browser's overdubs check: the request it would run.
	SongSaveAnswer (*save_song)(std::string_view path, bool may_overwrite, bool collect) = nullptr;
};

/// @brief Install @p calls; a default-constructed value restores the real calls.
void set_song_browser_calls(const SongBrowserCalls& calls);

/// @return The installed calls.
[[nodiscard]] const SongBrowserCalls& song_browser_calls();

} // namespace deluge::gui::load::seams
