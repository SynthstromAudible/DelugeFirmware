#pragma once

/// @file
/// @brief Where the pattern and MIDI device browsers' frozen answers live.
///
/// These browsers change the song and the card: a pattern pastes notes into the clip and opens undo actions, a
/// definition load or save links the MIDI track to a file, and a save writes one. So a frame of them is compared on
/// that as well as on the screen. Both sides of `pattern_browser_differential_spec.cpp` write it into the `calls` line
/// of `browser_digest` (`song_browser_answers.h`): the clip's notes, the undo log's newest action, the track's linked
/// definition and the visit's folder as the card holds it.

#include <cstdlib>
#include <filesystem>

namespace deluge::ui::scenes::spec {

/// @brief Where the pattern and MIDI device browsers' frozen cases are: `$PATTERN_BROWSER_ORACLE_OUT` when it is set
///        (the freezer writes there), the source tree's otherwise.
inline std::filesystem::path pattern_browser_oracle_dir() {
	if (const char* const out = std::getenv("PATTERN_BROWSER_ORACLE_OUT"); out != nullptr && *out != '\0') {
		return std::filesystem::path{out};
	}
	return std::filesystem::path{GOLDEN_ROOT} / "ui" / "pattern_browser_oracle";
}

} // namespace deluge::ui::scenes::spec
