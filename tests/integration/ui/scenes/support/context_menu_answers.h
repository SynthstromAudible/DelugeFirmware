#pragma once

/// @file
/// @brief Where the song context menus' frozen answers live, and the text a frame's model digest holds for them.
///
/// The context menu draws no pads of its own, so a frame's comparable state beyond its OLED page is what the menu did
/// (`calls`), whether it is still up (`open`), the LEDs it set and the greyout it asks for. Both sides of
/// `context_menu_differential_spec.cpp` write that state with `menu_digest`, into `diff::Frame::model`.

#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>

namespace deluge::ui::scenes::spec {

/// @brief Where the song context menus' frozen cases are: `$CONTEXT_MENU_ORACLE_OUT` when it is set (the freezer
///        writes there), the source tree's otherwise.
inline std::filesystem::path context_menu_oracle_dir() {
	if (const char* const out = std::getenv("CONTEXT_MENU_ORACLE_OUT"); out != nullptr && *out != '\0') {
		return std::filesystem::path{out};
	}
	return std::filesystem::path{GOLDEN_ROOT} / "ui" / "context_menu_oracle";
}

/// @brief A frame's model digest: what the menu called, whether it is up, its LEDs and its greyout, one per line.
/// @param calls The calls since the last frame, space-separated, in the order they ran.
/// @param open Whether the menu is still up.
/// @param leds `NAME=on|off|blink` for each LED a song menu touches, space-separated, or empty while the menu is not
///             up (the view beneath it then sets its own).
/// @param greyout The greyout mask as `cols=0x........ rows=0x..`, or empty while the menu is not up.
[[nodiscard]] inline std::string menu_digest(std::string_view calls, bool open, std::string_view leds,
                                             std::string_view greyout) {
	std::string out;
	out.append("calls: ").append(calls).append("\nopen: ").append(open ? "yes" : "no").append("\nleds: ");
	out.append(leds).append("\ngreyout: ").append(greyout).append("\n");
	return out;
}

} // namespace deluge::ui::scenes::spec
