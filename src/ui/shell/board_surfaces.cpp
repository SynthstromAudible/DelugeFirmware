module;
#include "libdeluge/board.h"
#include "libdeluge/control_surface.h"
#include "libdeluge/display.h"
#include "libdeluge/signals.h"
#include <cstddef>

module deluge.ui.shell.board_surfaces;
import std.compat;
import deluge.ui.gfx.grid.pad_grid;
import deluge.ui.widgets.core.led_frame;
import deluge.ui.widgets.grid.frame;
import deluge.ui.shell.profile;
import deluge.ui.shell.surfaces;

namespace deluge::ui::shell {

// send_columns hands the whole ColumnPair straight to libdeluge rather than copying colour by
// colour, so the two colour types must be layout-identical -- same size, same alignment, same
// channel order. A silent mismatch would swap red and blue on every pad.
static_assert(std::is_standard_layout_v<gfx::Color>);
static_assert(std::is_standard_layout_v<DelugeColour>);
static_assert(sizeof(gfx::Color) == sizeof(DelugeColour));
static_assert(alignof(gfx::Color) == alignof(DelugeColour));
static_assert(offsetof(gfx::Color, r) == offsetof(DelugeColour, r));
static_assert(offsetof(gfx::Color, g) == offsetof(DelugeColour, g));
static_assert(offsetof(gfx::Color, b) == offsetof(DelugeColour, b));
static_assert(sizeof(ColumnPair) == kColumnPairLeds * sizeof(DelugeColour));

BoardSurfaceSet::BoardSurfaceSet(const DelugeBoard& board, const BoardProfile& profile) {
	build(board, profile);
}

bool BoardSurfaceSet::oled_busy(uint8_t index) {
	return deluge_display_busy_n(index);
}

void BoardSurfaceSet::blit(uint8_t index, std::span<const uint8_t> bytes, uint16_t w, uint16_t h) {
	deluge_display_blit_oled_n(index, bytes.data(), w, h);
}

uint32_t BoardSurfaceSet::pad_output_space() {
	return deluge_control_pad_output_space();
}

void BoardSurfaceSet::send_columns(uint8_t pair_index, const ColumnPair& pair) {
	deluge_control_set_pad_columns(pair_index, reinterpret_cast<const DelugeColour*>(pair.colours), kColumnPairLeds);
}

void BoardSurfaceSet::flash_pad(uint8_t x, uint8_t y, ui::widgets::grid::FlashColour colour) {
	// The PIC flashes main pads only: its SET_PAD_FLASHING command is `24 + y + 8 * x`, bytes 24..151
	// for the 16x8 main grid, and a sidebar index would run into the commands after it and switch
	// an indicator LED off. Legacy's `PadLEDs::flashMainPad` (`origin/main:src/deluge/hid/led/pad_leds.h`) addresses
	// the main grid alone too.
	const ui::gfx::grid::GridDimensions d = grid().grid().dims();
	if (x >= d.main_cols || y >= d.rows) {
		return;
	}
	// Column-major, `y + x * rows` (`flashMainPad` in `origin/main:src/deluge/hid/led/pad_leds.h`). Within the main
	// grid this is at most 127 on the Deluge's 16x8, so it fits the boundary's `uint8_t` index.
	const auto idx = static_cast<uint8_t>(y + x * d.rows);
	if (colour == ui::widgets::grid::FlashColour::Default) {
		deluge_control_flash_pad(idx);
		return;
	}
	deluge_control_flash_pad_colour(idx, static_cast<int32_t>(colour));
}

void BoardSurfaceSet::set_led(uint8_t board_led, bool on) {
	deluge_control_set_led(board_led, on);
}

void BoardSurfaceSet::set_signal_led(uint8_t signal, bool on) {
	deluge_signal_write(static_cast<DelugeSignal>(signal), on);
}

void BoardSurfaceSet::set_indicator(uint8_t which, const widgets::core::KnobIndicator& indicator) {
	// `which` passes straight through: it is an `IndicatorId` value, and that enum is numbered
	// `{Lower = 0, Upper = 1}` precisely so it matches the `whichKnob` (= mod encoder number) the
	// boundary expects. See the ordering note on `IndicatorId` (`ui/widgets/core/led_frame.cppm`).
	deluge_control_set_indicator(which, indicator.levels, 4);
}

void BoardSurfaceSet::flush() {
	deluge_control_flush();
}

} // namespace deluge::ui::shell
