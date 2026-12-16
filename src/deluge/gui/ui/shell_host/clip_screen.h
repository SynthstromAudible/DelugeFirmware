#pragma once

/// @file
/// @brief The host's `ClipScreen`: the bodies of an instrument clip screen's arms, moved here from
///        `InstrumentClipMinder::buttonAction` and `selectEncoderAction`, which call them too, so the keyboard scene
///        and the legacy clip screens run one copy.

#include <cstdint>

namespace deluge::ui::scenes::bind {
class ClipScreen;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief A clip screen's arm bodies (`shell_host/clip_screen.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::ClipScreen& clip_screen();

/// @brief The instrument clip root's main pad rows @p main_rows and sidebar rows @p side_rows (a bit each) asked to
///        draw again at once, as `main` asks; nothing while the root is not open (`shell_host/clip_screen.cpp`).
void redraw_clip_grid(uint32_t main_rows = 0xFFFFFFFF, uint32_t side_rows = 0xFFFFFFFF);

} // namespace deluge::gui::shell_host
