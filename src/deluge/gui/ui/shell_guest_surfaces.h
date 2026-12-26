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

#pragma once
#include "board_config.h"
#include "board_layout.hpp"
#include "libdeluge/board.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"
#include "ui/shell/scene_stack.h"
#include "ui/shell/surfaces.h"
#include "ui/widgets/core/led_frame.h"
#include "ui/widgets/grid/frame.h"

import std.compat;

import deluge.ui.gfx.color;
import deluge.ui.gfx.oled.geometry;

namespace deluge::gui::ui {

/// @brief Copy @p src over @p dest, two 1-bpp page-major panels of @p width by @p height: all of it, or only the
///        rectangle @p only (panel coordinates), leaving the rest of @p dest as it is.
void copyOledPage(std::span<const uint8_t> src, std::span<uint8_t> dest, int32_t width, int32_t height,
                  std::optional<deluge::ui::gfx::oled::Rect> only);

/// @brief The `SurfaceSet` the shell renders through while it runs as a *guest* inside the legacy
///        app: every sink forwards to legacy's own display and pad drivers instead of to libdeluge.
///
/// `deluge::ui::shell::BoardSurfaceSet` is the same seam bound straight to libdeluge, for when the
/// shell is the host. This class is its twin for the guest case: legacy still owns the panel and
/// the pad bus, so the guest hands its rendered frames to `OLED::main` / `PadLEDs::image` and lets
/// legacy's existing send paths push them.
///
/// **Copy, not alias -- and why.** The framebuffer formats are byte-identical, but aliasing is not
/// free: the guest's `Main` surface cannot simply *be* `OLED::main`'s storage, and the grid
/// surface's rows cannot alias `PadLEDs::image` through `PadGrid::row(y)`. Neither half works:
///
///  - The **grid cannot alias at all.** `PadGrid` (`deluge.ui.gfx.grid.pad_grid`) stores
///    `cells_[kMaxGridRows][kMaxGridCols]` inline -- a 32-column row stride -- while
///    `PadLEDs::image` (`hid/led/pad_leds.h`) is `[kDisplayHeight][kDisplayWidth +
///    kSideBarWidth]`, an 18-column stride. The strides differ, the storage is a member rather than
///    a span, and `PadGrid`'s doc says so in as many words: `row(y)` is the seam for *copying* a
///    single row to or from that legacy buffer, never for reinterpreting the whole array.
///  - The **OLED could alias but must not.** `OLED::main` is an `OwnedCanvas`
///    (`deluge.ui.gfx.oled.canvas`) over its own 768-byte store, and `OLED::clearMainImage`
///    (`hid/display/oled.cpp`) zeroes it -- from seventeen legacy call sites (grep
///    `clearMainImage()` across `src/deluge`, less its declaration and its definition), including
///    `doAnyPendingOLEDRendering` (`gui/ui/ui.cpp`), which clears it immediately before
///    asking each open UI to re-render. The shell is retained-mode: `Shell::flush`
///    blits only a surface whose `blit_pending` a repaint raised. An
///    aliased buffer that legacy zeroed between two shell renders would go blank with nothing to
///    tell the shell to paint it again.
///
/// So the guest copies, and the copy is measured rather than assumed -- see the three constants
/// below and `blit()` / `send_columns()`.
class GuestSurfaceSet final : public deluge::ui::shell::SurfaceSet {
public:
	/// @brief Bytes copied into `OLED::main` by one `blit()` of the main panel.
	///
	/// The whole 1-bpp page-major frame: 128 x 48 / 8.
	///
	/// **This is a per-tick cost, not a per-second one, and deliberately stated that way.** The OLED
	/// path has no diff -- `Shell::flush` blits a surface unconditionally once it has rendered, which
	/// `Shell::flush` records as the reason the OLED half may not over-arm the way the
	/// grid half may. So the cost is 768 B on every tick in which the panel re-rendered, and the
	/// only ceiling is the host's tick rate: several `next_timer()` overrides return 0 ("as soon as
	/// possible"), so there is no millisecond floor to quote. The fastest *fixed* cadence in the
	/// tree that arms an OLED gate is `RecorderScene`'s `kRecorderPollMs = 10`
	/// (`src/ui/scenes/recorder/recorder_scene.h`), which takes `Scene::timer_repaints()`'s
	/// `{.oled = true, .grid = true}` default because it does not override it
	/// -- 768 B x 100/s = 76.8 kB/s on one panel, and a floor rather than a ceiling.
	///
	/// For scale, legacy already memcpys up to this whole image per frame in
	/// `copyBackgroundAroundForeground` (`hid/display/oled.cpp`) whenever a console or popup is
	/// up.
	static constexpr uint32_t kOledCopyBytesPerBlit = OLED_MAIN_WIDTH_PIXELS * OLED_MAIN_HEIGHT_PIXELS / 8;

	/// @brief Bytes written into `PadLEDs::image` by one `send_columns()`.
	///
	/// Sixteen pads -- two columns of eight -- as two strided eight-cell column writes.
	static constexpr uint32_t kGridCopyBytesPerColumnPair =
	    deluge::ui::shell::kColumnPairLeds * sizeof(deluge::ui::gfx::Color);

	/// @brief Bytes written into `PadLEDs::image` by a flush that re-sends every column pair.
	///
	/// Nine pairs on the Deluge (16 main + 2 sidebar columns), so exactly `sizeof(PadLEDs::image)`
	/// -- asserted against it in the .cpp.
	///
	/// **The bound here is the diff, not a cadence** -- a shipped scene already exceeds any fixed
	/// ceiling. `AudioClipScene::next_timer()` returns `0u` for as long as the playhead is live
	/// (`src/ui/scenes/audio_clip/audio_clip_scene.cpp`) with `{.oled = false, .grid = true}`
	/// (`AudioClipScene::timer_repaints`), so the grid gate arms on **every tick** and there is no
	/// millisecond ceiling to name. What makes that free is that `Shell::flush` diffs each pair
	/// against `last_sent` before calling `send_columns` at all (`Shell::flush`): a tick
	/// in which no pad changed colour costs zero bytes however fast the ticks come, and the 432 B
	/// above is the cost of a *full repaint*, not of a tick. The real figure is 48 B x (pairs whose
	/// colours actually changed).
	///
	/// Legacy's own `sortLedsForCol` (`hid/led/pad_leds.cpp`) already copies these same 16
	/// colours into a `doubleColumn` for every pair it sends, so the guest adds one copy of that
	/// same size per pair, not a new order of cost.
	static constexpr uint32_t kGridCopyBytesPerFullFlush =
	    kGridCopyBytesPerColumnPair * ((kDisplayWidth + kSideBarWidth) / 2);

	/// @brief Build the guest's surfaces for \p board as described by \p profile.
	/// @param board Board capability descriptor, normally `deluge::ui::shell::kDelugeBoard`.
	/// @param profile The matching board profile.
	GuestSurfaceSet(const DelugeBoard& board, const deluge::ui::shell::BoardProfile& profile);

	bool oled_busy(uint8_t index) override;
	void blit(uint8_t index, std::span<const uint8_t> bytes, uint16_t w, uint16_t h) override;
	uint32_t pad_output_space() override;
	void send_columns(uint8_t pair_index, const deluge::ui::shell::ColumnPair& pair) override;
	/// @brief Flash main pad (@p x, @p y) through `PadLEDs::flashMainPad`, legacy's own shortcut
	///        flash, with @p colour's code.
	///
	/// A sidebar pad is dropped: `flashMainPad` addresses the main grid only.
	/// @param x Pad column.
	/// @param y Pad row.
	/// @param colour The flash's colour code.
	void flash_pad(uint8_t x, uint8_t y, deluge::ui::widgets::grid::FlashColour colour) override;
	void set_led(uint8_t board_led, bool on) override;
	/// @brief Restore legacy's state for an LED the shell has stopped declaring.
	///
	/// The state is legacy's `ledStates[]` shadow from the moment the guest first took the LED, the same
	/// `returnToState` rule legacy's own blinker folds back by (`blinkLed` records it and `updateBlinkingLedStates`
	/// folds back to it, both in `hid/led/indicator_leds.cpp`). An LED legacy has started blinking since is left to
	/// that blinker, and one legacy has written over the guest's last value since keeps legacy's write.
	/// @param board_led An `indicator_leds::LED` value.
	void release_led(uint8_t board_led) override;
	void set_signal_led(uint8_t signal, bool on) override;
	void set_indicator(uint8_t which, const deluge::ui::widgets::core::KnobIndicator& indicator) override;
	[[nodiscard]] bool indicator_overwritten(uint8_t which) override;
	void flush() override;

	/// @brief Does this board's `SurfaceRole::Main` surface have somewhere to go?
	///
	/// Legacy owns exactly one framebuffer, `OLED::main`, at exactly one geometry. A profile whose
	/// Main surface is a different shape (or which declares no Main surface at all) has nowhere to
	/// put its bytes, and `blit()` drops them rather than showing half a frame. That is a
	/// configuration error, not a runtime condition, so it is reported here for the caller
	/// (`ShellHostUI`) to refuse to open on rather than discovered as a blank screen.
	///
	/// The question asked is the panel's **shape**, and it is asked through the same predicate
	/// `blit()` enforces (`fits_legacy_panel`, in the .cpp), so this cannot promise more than the
	/// guard delivers. A byte-count comparison would not do: a 64x96 panel is also 768 bytes, so a size
	/// check would say yes and every frame would then be dropped silently -- exactly the blank
	/// screen this accessor exists to let the caller refuse.
	/// @return True if `blit()` will actually reach the panel.
	bool canReachMainPanel() const { return mainIndex_ >= 0; }

	/// @brief Blit only @p only of the guest's page over what legacy's `OLED::main` holds, or the whole page when none:
	///        the guest's transparent scenes over a view that is not a scene (`ShellHostUI::oledFootprint`).
	void setOledFootprint(std::optional<deluge::ui::gfx::oled::Rect> only) { oledFootprint_ = only; }

	/// @brief Start a guest session: legacy owns every LED again, so none is held and the shell's
	///        LED shadow is marked unsent; the main columns are the guest's again.
	///
	/// Called when the guest opens. Legacy redraws its LEDs while the guest is shut, so a state the
	/// shell sent in an earlier session says nothing about the board now: every LED the session
	/// declares is sent on its first tick, and a release restores only a state saved in this session.
	void begin_session();

	/// @brief Watch @p stack for which pad regions its scenes own.
	/// @param stack The shell's stack, which outlives this object's use of it.
	void observe(const deluge::ui::shell::SceneStack& stack) { stack_ = &stack; }

	/// @brief Which pad regions the scenes on the watched stack draw (`Scene::pad_regions`).
	///
	/// A region none draws is the UI underneath's: `send_columns` writes none of its columns to
	/// `PadLEDs::image`.
	/// A root scene at the bottom counts only while nothing above it takes input: with a menu open over the root
	/// view, the regions the menu leaves are the root view's own (`ShellRootView`), drawn and pressed through it.
	/// @return The union of the counted scenes' regions, or `All` when no stack is watched.
	deluge::ui::shell::PadRegions owned_regions() const;

	/// @brief Write the owned columns of the shell grid into `PadLEDs::image` and send their column
	///        pairs: those pads become the guest's after the UI underneath has drawn them.
	void take_grid();

	/// @brief Leave the main columns (0-15) to legacy, or take them back: while held, `send_columns` and
	///        `take_grid` write none of them, so legacy's own horizontal scroll can animate `PadLEDs::image`.
	/// @param hold Whether legacy has the main columns.
	void hold_main_columns(bool hold) { mainHeld_ = hold; }
	/// @brief Whether legacy has the main columns (`hold_main_columns`).
	[[nodiscard]] bool main_columns_held() const { return mainHeld_; }

	/// @brief The regions of the shell grid a root scene beneath an input scene (a menu over the root view) changed
	///        since the last call. Those pads are the root view's (`owned_regions`), so `send_columns` leaves them; the
	///        root view copies them out through its own `renderMainPads`/`renderSidebar` once the host asks legacy to
	///        draw them. Read from the composed grid, not the sends, so the pad-output budget does not hide a change.
	/// @return None on the first call under a menu (legacy has just drawn all of them), and whenever no root scene is
	///         beneath an input scene.
	[[nodiscard]] deluge::ui::shell::PadRegions take_root_redraws();

private:
	/// @brief Is column pair @p pair_index in a region @p owned holds?
	/// @param owned The regions the guest draws.
	/// @param pair_index The pair, counted from column 0.
	/// @return True for a main-grid pair under `Main`, or the sidebar pair under `Sidebar`.
	static bool pair_owned(deluge::ui::shell::PadRegions owned, uint8_t pair_index);

	/// The stack `owned_regions` reads, or null for "everything owned".
	const deluge::ui::shell::SceneStack* stack_ = nullptr;
	/// Number of `indicator_leds::LED` values: `NUM_LED_COLS * NUM_LED_ROWS`.
	static constexpr size_t kLegacyLeds = NUM_LED_COLS * NUM_LED_ROWS;
	/// Whether the guest has written each LED since it last handed it back.
	std::array<bool, kLegacyLeds> held_{};
	/// Legacy's `ledStates[]` value for each held LED, read when the guest took it.
	std::array<bool, kLegacyLeds> legacyState_{};
	/// The value the guest last wrote to each held LED.
	std::array<bool, kLegacyLeds> guestState_{};
	/// libdeluge display index of the `SurfaceRole::Main` surface, or -1 if this board has none
	/// that legacy's single `OLED::main` can hold. Resolved once in the constructor.
	int8_t mainIndex_ = -1;
	/// What `blit` copies of the guest's page; all of it when none.
	std::optional<deluge::ui::gfx::oled::Rect> oledFootprint_;
	/// Legacy's scroll has the main columns (`hold_main_columns`).
	bool mainHeld_ = false;
	/// The root scene's pads, as `take_root_redraws` last saw them under an input scene; none while no root scene is
	/// beneath one.
	std::optional<std::array<std::array<deluge::ui::gfx::Color, kDisplayWidth + kSideBarWidth>, kDisplayHeight>>
	    rootSeen_;

	/// @brief Is the stack's bottom scene a root scene with an input scene above it (a menu over the root view)?
	[[nodiscard]] bool root_beneath_input() const;
};

} // namespace deluge::gui::ui
