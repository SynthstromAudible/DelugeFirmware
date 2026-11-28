#pragma once

/// @file
/// @brief Test-only recorders inside the legacy song load and save browsers: where each hands off to its machine.
///
/// With nothing installed every call runs as it always does. The song-browser differential installs recorders so a
/// frozen case loads no song, writes no file and reads no preview, and records what the browser asked for instead.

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

/// @brief The legacy song browsers' hand-offs, one function each; null runs the real one.
struct SongBrowserCalls {
	/// `SongLoader::beginLoad`: the path it would stage. An error fails the stage with it; nothing leaves the load
	/// staging, where BACK cancels it.
	std::optional<Error> (*begin_load)(std::string_view path) = nullptr;
	/// `SongSaver::beginSave`, after the browser's overdubs check: the request it would run.
	SongSaveAnswer (*save_song)(std::string_view path, bool may_overwrite, bool collect) = nullptr;
	/// `LoadSongUI::dispatchPreview`: the song whose preview it would read. An error is shown as a failed read's is.
	std::optional<Error> (*preview)(std::string_view path) = nullptr;
};

/// @brief Install @p calls; a default-constructed value restores the real calls.
void set_song_browser_calls(const SongBrowserCalls& calls);

/// @return The installed calls.
[[nodiscard]] const SongBrowserCalls& song_browser_calls();

} // namespace deluge::gui::load::seams
