/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#include "gui/ui/shell_guest_surfaces.h"

#include "board_config.h"
#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "hid/display/oled.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "libdeluge/board.h"
#include "libdeluge/control_surface.h"
#include "libdeluge/signals.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"
#include "ui/shell/surfaces.h"
#include "ui/widgets/core/led_frame.h"
#include "ui/widgets/grid/frame.h"

import std.compat;

import deluge.ui.gfx.color;
import deluge.ui.gfx.oled.geometry;

using deluge::ui::gfx::Color;

namespace deluge::gui::ui {

using deluge::hid::display::OLED;
using deluge::ui::shell::ColumnPair;
using deluge::ui::shell::kColumnPairLeds;
using deluge::ui::shell::PadRegions;
using deluge::ui::shell::SurfaceRole;
using deluge::ui::widgets::core::KnobIndicator;

// The two framebuffer formats really are byte-identical, which is what the copies below rest on: the shell's Deluge
// geometry and legacy's OLED macros describe the same 1-bpp page-major 128x48 frame, and legacy's pad image is exactly
// the nine column pairs the shell sends. These are what make the copies below whole-buffer copies rather than
// conversions.
static_assert(deluge::ui::gfx::oled::kDelugeOled.width == OLED_MAIN_WIDTH_PIXELS);
static_assert(deluge::ui::gfx::oled::kDelugeOled.height == OLED_MAIN_HEIGHT_PIXELS);
static_assert(deluge::ui::gfx::oled::kDelugeOled.visible_top == OLED_MAIN_TOPMOST_PIXEL);
static_assert(deluge::ui::gfx::oled::kDelugeOled.bytes() == GuestSurfaceSet::kOledCopyBytesPerBlit);
static_assert(sizeof(PadLEDs::image) == GuestSurfaceSet::kGridCopyBytesPerFullFlush);
static_assert(GuestSurfaceSet::kGridCopyBytesPerColumnPair == 48);
static_assert(GuestSurfaceSet::kOledCopyBytesPerBlit == 768);
static_assert(GuestSurfaceSet::kGridCopyBytesPerFullFlush == 432);

namespace {
/// @brief Can a panel of this shape be handed to legacy's single `OLED::main`?
///
/// Shape, not byte count. Both are 768 bytes on the Deluge, but they are not the same question and
/// the difference is a blank screen: a 64x96 panel is *also* 768 bytes, would satisfy a size check,
/// and would then be dropped frame by frame by `blit`'s geometry guard with nothing saying why
/// `visible_top` is deliberately not compared -- it is a faceplate
/// fact about what the user can see, not about what fits in the buffer, and `blit` does not carry
/// it either.
///
/// The constructor and `blit` both go through this one predicate so the accessor's promise and the
/// guard that enforces it cannot drift apart.
bool fits_legacy_panel(uint16_t w, uint16_t h) {
	return w == OLED_MAIN_WIDTH_PIXELS && h == OLED_MAIN_HEIGHT_PIXELS;
}
} // namespace

GuestSurfaceSet::GuestSurfaceSet(const DelugeBoard& board, const deluge::ui::shell::BoardProfile& profile) {
	build(board, profile);
	// Resolved once, here, rather than per blit: `oled(SurfaceRole::Main)` is a linear scan, and
	// the answer cannot change -- `build()` is the only thing that assigns roles.
	const deluge::ui::shell::OledSurface* main = oled(SurfaceRole::Main);
	if (main != nullptr && fits_legacy_panel(main->geometry.width, main->geometry.height)) {
		mainIndex_ = static_cast<int8_t>(main->index);
	}
}

bool GuestSurfaceSet::oled_busy(uint8_t index) {
	// `index` is deliberately ignored. Legacy's back-pressure on the display is not per-panel and
	// is not a transfer-in-flight flag at all: it is one gate on the shared pad-output bus, checked
	// once for the grid and the OLED together in `doAnyPendingUIRendering` (`gui/ui/ui.cpp`).
	// Read the braces there rather than the shape: the OLED push (`doAnyPendingOLEDRendering()`)
	// sits inside *two* enclosing guards -- the `pendingUIRenderingLock` re-entrancy guard, and the
	// pad-output-space `if`, whose body covers the grid render as well. This forwards to the second
	// of those, negated, and to nothing else.
	//
	// Not `deluge_display_busy_n()`, which is what `BoardSurfaceSet` uses (`ui/shell/board_surfaces.cpp`):
	// no file under `src/deluge/` calls `deluge_display_busy` or `deluge_display_busy_n` at all
	// (grepped repo-wide; the only callers are the BSPs that define them and `board_surfaces.cpp`).
	// A guest that consulted it would be inventing a policy legacy does not have. There is no
	// `deluge_display_busy` skip around `OLED::sendMainImage` (`hid/display/oled.cpp`), which gates
	// only on its own `needsSending` flag.
	(void)index;
	return deluge_control_pad_output_space()
	       <= static_cast<uint32_t>((kNumBytesInMainPadRedraw + kNumBytesInSidebarRedraw) * 2);
}

void GuestSurfaceSet::blit(uint8_t index, std::span<const uint8_t> bytes, uint16_t w, uint16_t h) {
	// Stands in for `OLED::sendMainImage` (`hid/display/oled.cpp`), legacy's push of a
	// rendered panel -- except that the guest does not push. It hands the frame to `OLED::main` and
	// raises legacy's own dirty flag through `OLED::markChanged` (`hid/display/oled.h`);
	// legacy's render loop then does the pushing, with its screensaver, console and popup
	// compositing intact. Blitting past legacy to `deluge_display_blit_oled` would skip all three.
	if (mainIndex_ < 0 || index != static_cast<uint8_t>(mainIndex_)) {
		return; // Legacy holds exactly one framebuffer; nothing else has anywhere to go.
	}
	const std::span<uint8_t> dest = OLED::main.bytes();
	if (!fits_legacy_panel(w, h) || bytes.size() != dest.size()) {
		// The constructor already rejected a Main surface of the wrong shape (`canReachMainPanel()`)
		// through this same predicate, so this is unreachable today. It is still checked, because a
		// partial copy would show a torn frame rather than fail: half a frame is worse than none.
		return;
	}
	// A whole-panel frame replaces whatever legacy drew there, so a side scroller legacy set going over it (a preset's
	// name, `InstrumentLoad::echoNavigation`) ends, as `doAnyPendingOLEDRendering` ends it before a view draws its
	// whole screen; under a footprint the UI beneath still shows around the guest, its scroller with it.
	if (!oledFootprint_.has_value()) {
		OLED::stopScrollingAnimation();
	}
	// kOledCopyBytesPerBlit (768 B). See the class doc for why this is a copy and not an alias.
	copyOledPage(bytes, dest, w, h, oledFootprint_);
	OLED::markChanged();
}

void copyOledPage(std::span<const uint8_t> src, std::span<uint8_t> dest, int32_t width, int32_t height,
                  std::optional<deluge::ui::gfx::oled::Rect> only) {
	if (!only.has_value()) {
		std::copy(src.begin(), src.end(), dest.begin());
		return;
	}
	// A byte holds eight rows of one column: row `y` is bit `y & 7` of page `y >> 3`.
	const int32_t x0 = std::max(only->x, 0);
	const int32_t x1 = std::min(only->right(), width);
	const int32_t y0 = std::max(only->y, 0);
	const int32_t y1 = std::min(only->bottom(), height);
	for (int32_t y = y0; y < y1; y++) {
		const auto bit = static_cast<uint8_t>(1u << (y & 7));
		const int32_t row = (y >> 3) * width;
		for (int32_t x = x0; x < x1; x++) {
			const auto i = static_cast<size_t>(row + x);
			dest[i] = static_cast<uint8_t>((dest[i] & ~bit) | (src[i] & bit));
		}
	}
}

uint32_t GuestSurfaceSet::pad_output_space() {
	// The same number legacy consults before pushing a pad column: `sendOutMainPadColours` gates on
	// `deluge_control_pad_output_space() <= kNumBytesInMainPadRedraw`
	// (`hid/led/pad_leds.cpp`, its test of that space) -- an all-or-nothing gate on the whole
	// eight-pair main grid. Legacy also asks the same question a column at a time, `<=
	// kNumBytesInColUpdateMessage`, inside `clearTickSquares` (`hid/led/pad_leds.cpp`, the
	// test) and `setTickSquares`; in both it sits three braces
	// deep -- inside `if (colsToSend)`, inside the `for (x)`, inside `if (colsToSend & (1 << x))` --
	// and `break`s out of the column loop, sending what fits and dropping the rest of that pass.
	// `Shell::flush` divides this by `kBytesPerColumnPair` (= `kNumBytesInColUpdateMessage` = 49,
	// `definitions_cxx.hpp`) for a per-pair budget, which is that second shape, except that it
	// re-arms the pairs it could not send instead of dropping them.
	return deluge_control_pad_output_space();
}

void GuestSurfaceSet::send_columns(uint8_t pair_index, const ColumnPair& pair) {
	// Stands in for `sortLedsForCol` (`hid/led/pad_leds.cpp`), legacy's pad-column send,
	// and is driven the way `sendOutMainPadColours` drives it -- one call per
	// column pair, with a single `deluge_control_flush()` afterwards, which is `flush()` below.
	//
	// The colours go into `PadLEDs::image` first and `sortLedsForCol` reads them back out, rather
	// than going straight to `deluge_control_set_pad_columns`. That is deliberate and is what keeps
	// the guest doing what legacy does: `sortLedsForCol` passes every pad through `prepareColour`
	// (`hid/led/pad_leds.cpp`), which applies the slow-flash cursor and the greyout, and it
	// leaves `image` holding what is on the pads for everything else that reads it (greyout
	// re-assessment, the zoom and scroll animations, a later full `sendOutMainPadColours`).
	//
	// Costs kGridCopyBytesPerColumnPair (48 B) per changed pair; see the class doc.
	//
	// @warning On a board with FEWER rows than legacy's `kDisplayHeight`, this writes rows
	//          0..rows-1 and `sortLedsForCol` still reads all eight (`hid/led/pad_leds.cpp`),
	//          so the rows above the board's go out as whatever `image` last held. Deliberately not
	//          zeroed: those rows are not the shell's to own, and blanking them would be the guest
	//          inventing a policy about legacy's buffer. Hypothetical-board only -- every board in
	//          the tree is 8 rows -- and uncovered by the specs.
	const uint8_t x0 = static_cast<uint8_t>(pair_index * 2);
	const uint8_t x1 = static_cast<uint8_t>(x0 + 1);
	if (x1 >= kDisplayWidth + kSideBarWidth) {
		return; // A pair past legacy's 18 columns has no cells in `image` to write.
	}
	// Unpacked exactly the way `read_column_pair` packed it (`read_column_pair` in `ui/shell/shell.cpp`): `rows`
	// colours from column x0, then `rows` from x1, where `rows` is the grid's row count clamped to
	// half a pair. Mirroring that expression rather than hardcoding 8 is what stops a board with
	// fewer rows silently reading the second column from the wrong offset.
	const uint8_t rows =
	    std::min<uint8_t>(std::min<uint8_t>(grid().grid().dims().rows, kColumnPairLeds / 2), kDisplayHeight);
	if (!pair_owned(owned_regions(), pair_index) || (mainHeld_ && x1 < kDisplayWidth)) {
		// These pads are the UI underneath's, as under `SoundEditor`, which draws none (`renderMainPads` answers "show
		// root UI", `origin/main:src/deluge/gui/ui/sound_editor.cpp`), and as the sidebar is under a keyboard. A
		// scene's blink over them comes through `flash_pad`, not as pixels.
		return;
	}
	for (uint8_t y = 0; y < rows; y++) {
		PadLEDs::image[y][x0] = pair.colours[y];
		PadLEDs::image[y][x1] = pair.colours[rows + y];
	}
	PadLEDs::sortLedsForCol(x0);
}

void GuestSurfaceSet::flash_pad(uint8_t x, uint8_t y, deluge::ui::widgets::grid::FlashColour colour) {
	// `SoundEditor::blinkShortcut`'s own call (`origin/main:src/deluge/gui/ui/sound_editor.cpp`): the PIC plays the
	// flash over whatever the pad holds, so it shows whether the guest or the UI underneath drew it.
	if (x >= kDisplayWidth || y >= kDisplayHeight) {
		return;
	}
	PadLEDs::flashMainPad(x, y, static_cast<int32_t>(colour));
}

PadRegions GuestSurfaceSet::owned_regions() const {
	if (stack_ == nullptr) {
		return PadRegions::All;
	}
	// A root scene at the bottom is its own host's while anything above it takes input (a menu open over the root
	// view): the regions the menu leaves are the root view's to draw and to be pressed.
	const std::span<deluge::ui::shell::Scene* const> scenes = stack_->scenes();
	const bool skip_root = root_beneath_input();
	PadRegions owned = PadRegions::None;
	for (size_t i = skip_root ? 1 : 0; i < scenes.size(); i++) {
		owned |= scenes[i]->pad_regions();
	}
	return owned;
}

bool GuestSurfaceSet::root_beneath_input() const {
	if (stack_ == nullptr) {
		return false;
	}
	const std::span<deluge::ui::shell::Scene* const> scenes = stack_->scenes();
	return !scenes.empty() && scenes.front()->is_root() && stack_->has_input_scene_above_root();
}

PadRegions GuestSurfaceSet::take_root_redraws() {
	if (!root_beneath_input()) {
		rootSeen_.reset();
		return PadRegions::None;
	}
	const deluge::ui::gfx::grid::PadGrid& g = grid().grid();
	const PadRegions owned = owned_regions();
	const int32_t rows = std::min<int32_t>(g.dims().rows, kDisplayHeight);
	const int32_t cols = std::min<int32_t>(g.dims().cols(), kDisplayWidth + kSideBarWidth);
	// The first look, as the menu opens over the root view: the pads hold what legacy drew there as it opened, from the
	// grid the root scene had drawn before the tick that opened the menu. That tick's own render (a learn flash put
	// out by the press that opened it) has not reached them, so the first look compares against the pads themselves.
	if (!rootSeen_.has_value()) {
		rootSeen_.emplace();
		for (int32_t y = 0; y < rows; y++) {
			for (int32_t x = 0; x < cols; x++) {
				(*rootSeen_)[y][x] = PadLEDs::image[y][x];
			}
		}
	}
	PadRegions redrawn = PadRegions::None;
	for (int32_t x = 0; x < cols; x++) {
		const bool main = x < kDisplayWidth;
		if (pair_owned(owned, static_cast<uint8_t>(x / 2)) || (mainHeld_ && main)) {
			continue;
		}
		for (int32_t y = 0; y < rows; y++) {
			const Color now = g.at(static_cast<uint8_t>(x), static_cast<uint8_t>(y));
			Color& seen = (*rootSeen_)[y][x];
			if (now.r != seen.r || now.g != seen.g || now.b != seen.b) {
				seen = now;
				redrawn |= main ? PadRegions::Main : PadRegions::Sidebar;
			}
		}
	}
	return redrawn;
}

bool GuestSurfaceSet::pair_owned(PadRegions owned, uint8_t pair_index) {
	const bool main = pair_index * 2 + 1 < kDisplayWidth;
	return deluge::ui::shell::holds(owned, main ? PadRegions::Main : PadRegions::Sidebar);
}

void GuestSurfaceSet::take_grid() {
	const deluge::ui::gfx::grid::PadGrid& g = grid().grid();
	const PadRegions owned = owned_regions();
	const int32_t rows = std::min<int32_t>(g.dims().rows, kDisplayHeight);
	const int32_t cols = std::min<int32_t>(g.dims().cols(), kDisplayWidth + kSideBarWidth);
	for (int32_t x = 0; x + 1 < cols; x += 2) {
		if (!pair_owned(owned, static_cast<uint8_t>(x / 2)) || (mainHeld_ && x + 1 < kDisplayWidth)) {
			continue;
		}
		for (int32_t y = 0; y < rows; y++) {
			PadLEDs::image[y][x] = g.at(static_cast<uint8_t>(x), static_cast<uint8_t>(y));
			PadLEDs::image[y][x + 1] = g.at(static_cast<uint8_t>(x + 1), static_cast<uint8_t>(y));
		}
		PadLEDs::sortLedsForCol(x);
	}
	deluge_control_flush();
}

void GuestSurfaceSet::set_led(uint8_t board_led, bool on) {
	// Replaces `setLedState` (`hid/led/indicator_leds.cpp`) -- and calls it, rather than the
	// `deluge_control_set_led` inside it, for two reasons. It keeps legacy's `ledStates[]`
	// shadow true, so the LEDs are coherent when the guest closes; and its default
	// `allowContinuedBlinking = false` stops any legacy blinker on that LED
	// (`stopLedBlinking`), which is right, because while the guest is open the shell's
	// own `LedFrame` owns the blink phase.
	//
	// `board_led` passes straight through: the board profile's `led_by_button` values ARE
	// `indicator_leds::LED`'s underlying values, `x + y * NUM_LED_COLS`
	// (`ui/shell/profiles/deluge.cpp`, each entry citing its own line of `indicator_leds.h`).
	if (board_led < kLegacyLeds && !held_[board_led]) {
		held_[board_led] = true;
		legacyState_[board_led] = indicator_leds::ledStates[board_led];
	}
	if (board_led < kLegacyLeds) {
		guestState_[board_led] = on;
	}
	indicator_leds::setLedState(static_cast<indicator_leds::LED>(board_led), on);
}

void GuestSurfaceSet::set_signal_led(uint8_t signal, bool on) {
	deluge_signal_write(static_cast<DelugeSignal>(signal), on);
}

void GuestSurfaceSet::release_led(uint8_t board_led) {
	if (board_led >= kLegacyLeds || !held_[board_led]) {
		return;
	}
	held_[board_led] = false;
	const auto led = static_cast<indicator_leds::LED>(board_led);
	if (indicator_leds::getLedBlinkerIndex(led) != 255
	    || indicator_leds::ledStates[board_led] != guestState_[board_led]) {
		return;
	}
	indicator_leds::setLedState(led, legacyState_[board_led]);
}

void GuestSurfaceSet::begin_session() {
	held_.fill(false);
	mainHeld_ = false;
	leds().sent_once.fill(false);
	// Legacy has drawn the pads since too: the session's first flush sends every column pair.
	std::fill(std::begin(grid().sent_once), std::end(grid().sent_once), false);
}

void GuestSurfaceSet::set_indicator(uint8_t which, const KnobIndicator& indicator) {
	// Replaces `actuallySetKnobIndicatorLevel` (`hid/led/indicator_leds.cpp`), whose whole body is the conversion from
	// one scalar level to four per-segment brightnesses followed by the boundary call to
	// `deluge_control_set_indicator`. The shell has already done that conversion -- `KnobIndicator` IS the four segment
	// levels (`KnobIndicator` in `ui/widgets/core/led_frame.h`) -- so there is no scalar to hand the legacy function,
	// and forwarding to it would mean inventing a level to convert back from.
	//
	// `which` passes straight through, as it does in `BoardSurfaceSet::set_indicator`: `IndicatorId` is numbered
	// `{Lower = 0, Upper = 1}` to match legacy's `whichKnob` mod-encoder number.
	deluge_control_set_indicator(which, indicator.levels, static_cast<uint8_t>(std::size(indicator.levels)));
	// Legacy's shadow no longer names the indicator: its next level is written whatever it is, and that write tells the
	// shell its indicator was drawn over.
	indicator_leds::handOverKnobIndicator(which);
}

bool GuestSurfaceSet::indicator_overwritten(uint8_t which) {
	return indicator_leds::knobIndicatorOverwritten(which);
}

void GuestSurfaceSet::flush() {
	// The `deluge_control_flush()` that legacy calls once after a run of `sortLedsForCol`s
	// (`sendOutMainPadColours` and `sendOutSidebarColours` in `hid/led/pad_leds.cpp`) --
	// which is also what `sortLedsForCol`'s own comment above its definition asks its callers to do, under
	// that call's older name.
	// `Shell::flush` calls this at most once per tick, and only when something was actually sent
	// (`Shell::flush`).
	deluge_control_flush();
}

} // namespace deluge::gui::ui
