#pragma once

/// @file
/// @brief Where the browsers' frozen answers live, and the text a frame's model digest holds for them.
///
/// Beyond the OLED page and the pads, what a frame of a song browser can be compared on is: which screen is up
/// (`top`), what it handed its machine (`calls`), its LEDs, the name in the text field and the selected entry. Both
/// sides of `song_browser_differential_spec.cpp` write that state with `browser_digest`, into `diff::Frame::model`.

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <string>
#include <string_view>

namespace deluge::ui::scenes::spec {

/// @brief Where the song browsers' frozen cases are: `$SONG_BROWSER_ORACLE_OUT` when it is set (the freezer writes
///        there), the source tree's otherwise.
inline std::filesystem::path song_browser_oracle_dir() {
	if (const char* const out = std::getenv("SONG_BROWSER_ORACLE_OUT"); out != nullptr && *out != '\0') {
		return std::filesystem::path{out};
	}
	return std::filesystem::path{GOLDEN_ROOT} / "ui" / "song_browser_oracle";
}

/// @brief Where the preset and kit-row save browsers' frozen cases are: `$PRESET_BROWSER_ORACLE_OUT` when it is set
///        (the freezer writes there), the source tree's otherwise.
inline std::filesystem::path preset_browser_oracle_dir() {
	if (const char* const out = std::getenv("PRESET_BROWSER_ORACLE_OUT"); out != nullptr && *out != '\0') {
		return std::filesystem::path{out};
	}
	return std::filesystem::path{GOLDEN_ROOT} / "ui" / "preset_browser_oracle";
}

/// @brief A frame's model digest, one field per line.
/// @param top Which screen is up: `load`, `save`, `preset`, `kitrow`, `overwrite`, `options`, `delete` or `none`.
/// @param calls The hand-offs since the last frame, space-separated, in the order they ran.
/// @param leds `NAME=on|off|blink` for each LED the browsers touch, space-separated.
/// @param dir The folder listed.
/// @param entered The name in the text field.
/// @param selected The selected entry's index, -1 for none.
[[nodiscard]] inline std::string browser_digest(std::string_view top, std::string_view calls, std::string_view leds,
                                                std::string_view dir, std::string_view entered, int32_t selected) {
	return std::format("top: {}\ncalls: {}\nleds: {}\ndir: {}\nentered: {}\nselected: {}\n", top, calls, leds, dir,
	                   entered, selected);
}

/// @brief @p model without SESSION's and CLIP's LEDs: the knobs declare them (`ModKnobs::leds`) beneath every UI, so
///        a browser's frames do not compare them; legacy's frames hold whatever an earlier `setModLedStates` left.
[[nodiscard]] inline std::string without_view_leds(std::string model) {
	for (const std::string_view name : {std::string_view{" SESSION_VIEW="}, std::string_view{" CLIP_VIEW="}}) {
		if (const size_t at = model.find(name); at != std::string::npos) {
			const size_t end = model.find_first_of(" \n", at + name.size());
			model.erase(at, (end == std::string::npos ? model.size() : end) - at);
		}
	}
	return model;
}

} // namespace deluge::ui::scenes::spec
