#pragma once

/// @file
/// @brief Where the preset load browser's frozen answers live, and the text a frame's model digest holds for what a
///        load did to the song.
///
/// A load browser changes the song as it scrolls, so a frame of it is compared on the song as well as on the screen:
/// what the browsed clip plays, how many outputs the song has, which instruments are hibernating, and, for a kit row,
/// the row's drum. Both sides of `preset_load_differential_spec.cpp` write that with `song_digest`, into the
/// `calls` line of `browser_digest` (`song_browser_answers.h`).

#include <cstdlib>
#include <filesystem>

namespace deluge::ui::scenes::spec {

/// @brief Where the preset load browser's frozen cases are: `$PRESET_LOAD_ORACLE_OUT` when it is set (the freezer
///        writes there), the source tree's otherwise.
inline std::filesystem::path preset_load_oracle_dir() {
	if (const char* const out = std::getenv("PRESET_LOAD_ORACLE_OUT"); out != nullptr && *out != '\0') {
		return std::filesystem::path{out};
	}
	return std::filesystem::path{GOLDEN_ROOT} / "ui" / "preset_load_oracle";
}

} // namespace deluge::ui::scenes::spec
