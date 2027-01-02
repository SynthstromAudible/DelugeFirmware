#pragma once

/// @file
/// @brief What the board shows, read where the shell puts it: the panel's last frame, the pads, and the button LEDs.

#include "app/ui_host.h"
#include "ui/scenes/profile.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>

extern "C" const uint8_t* host_script_led_shadow(void);

import deluge.ui.gfx.color;
import deluge.ui.gfx.grid.pad_grid;
import deluge.ui.widgets.core.led_frame;
import deluge.ui.shell.profile;
import deluge.ui.shell.surfaces;

namespace deluge::ui::scenes::spec {

/// @brief Ticks the shell now, so the board shows what the scenes declare after the last step.
inline void tick_shell() {
	deluge::app::UiHost& runtime = deluge::app::ui_host();
	runtime.tick(runtime.now_ms(), runtime.current_host());
}

/// @return The frame the shell last drew for the main panel, page-major; empty before the surfaces are built.
inline std::span<const uint8_t> shell_oled() {
	const shell::OledSurface* main = deluge::app::ui_host().surfaces().oled(shell::SurfaceRole::Main);
	return main != nullptr ? std::span<const uint8_t>{main->canvas.bytes()} : std::span<const uint8_t>{};
}

/// @brief Copies the pads as the shell draws them into @p out, rows of `{r, g, b}` cells, with any greyout settled: a
///        fade still running is finished and the grid drawn again first, as legacy's
/// `PadLEDs::skipGreyoutFade` (`origin/main:src/deluge/hid/led/pad_leds.h`).
template <typename Rows>
void shell_pads(Rows& out) {
	deluge::app::UiHost& runtime = deluge::app::ui_host();
	if (runtime.shell().greyout_fading()) {
		// Settled and drawn again at the shell's own clock, so no time passes for anything else that ticks.
		runtime.shell().skip_greyout_fade();
		runtime.tick(runtime.shell().last_tick_ms(), runtime.current_host());
	}
	shell::GridSurface& surface = runtime.surfaces().grid();
	if (!surface.grid_storage.has_value()) {
		return;
	}
	const gfx::grid::PadGrid& grid = surface.grid();
	for (size_t y = 0; y < out.size() && y < grid.dims().rows; ++y) {
		for (size_t x = 0; x < out[y].size() && x < grid.dims().cols(); ++x) {
			const gfx::Color c = grid.at(static_cast<uint8_t>(x), static_cast<uint8_t>(y));
			out[y][x] = {c.r, c.g, c.b};
		}
	}
}

/// @return Whether the board shows @p button's LED lit: the last state the shell sent it, off if never sent.
inline bool led_lit(shell::ButtonId button) {
	const std::span<const int8_t> by_button = deluge_profile().led_by_button;
	const size_t id = std::to_underlying(button);
	if (id >= by_button.size() || by_button[id] < 0) {
		return false;
	}
	return host_script_led_shadow()[by_button[id]] != 0;
}

/// @return Whether the shell blinks @p button's LED.
inline bool led_blinking(shell::ButtonId button) {
	return deluge::app::ui_host().shell().led_blinking(static_cast<widgets::core::LedId>(button));
}

} // namespace deluge::ui::scenes::spec
