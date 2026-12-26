#pragma once
#include "libdeluge/board.h"
#include "ui/shell/profile.h"
#include "ui/widgets/core/led_frame.h"
#include "ui/widgets/core/repaint_gate.h"
#include "ui/widgets/core/style.h"
#include "ui/widgets/grid/frame.h"

import std.compat;

import deluge.ui.gfx.grid.pad_grid;
import deluge.ui.gfx.oled.canvas;

namespace deluge::ui::shell {

/// @brief How many OLED panels the surface pool holds. A board that declares more is clamped.
inline constexpr uint8_t kMaxOled = 4;
/// @brief Framebuffer bytes reserved per OLED surface: the largest panel the shell supports
///        (128x64 at 1bpp). Every surface gets this much whatever its declared geometry, so the
///        pool is one fixed-size block with no allocation.
inline constexpr size_t kOledStorageBytes = 128 * 64 / 8;
/// @brief LEDs in one main-grid column pair: two columns of eight pads.
inline constexpr uint8_t kColumnPairLeds = 16;
/// @brief Column-pair capacity, sized to `ui::gfx::grid::kMaxGridCols / 2`.
inline constexpr uint8_t kMaxColumnPairs = ui::gfx::grid::kMaxGridCols / 2;

/// @brief Bytes in one main-grid column-pair send, for `Shell::flush`'s pad-output-space budget.
///
/// Legacy: `kNumBytesInColUpdateMessage = 49` and `kNumBytesInMainPadRedraw = kNumBytesInColUpdateMessage * 8` for the
/// whole 8-pair main grid (both in `src/definitions_cxx.hpp`), so one pair's message is `kNumBytesInMainPadRedraw / 8`
/// bytes -- 49, the same number as `kNumBytesInColUpdateMessage` itself, since the main grid is exactly 8 pairs of one
/// message each. `tests/unit/ui/shell/flush_spec.cpp` copies that expression and `static_assert`s it against this
/// literal, so this file never includes `definitions_cxx.hpp` (no libdeluge includes outside `board_surfaces.cpp`).
inline constexpr uint32_t kBytesPerColumnPair = 49;

/// @brief One OLED panel the shell can render into and flush.
///
/// The canvas draws over the pool storage `SurfaceSet::build()` handed it; `geometry` is that
/// same geometry kept alongside so callers need not go back through `canvas.geometry()`.
struct OledSurface {
	/// @brief Construct an unbuilt surface: an empty canvas with zero geometry.
	///
	/// The pool is a plain array, so every slot is default-constructed before
	/// `SurfaceSet::build()` fills in the ones the board actually has. `Canvas` has no default
	/// constructor; an empty span with a zero geometry satisfies its `storage.size() >= bytes()`
	/// precondition and draws nothing.
	OledSurface() : canvas(std::span<uint8_t>{}, ui::gfx::oled::Geometry{0, 0, 0}) {}

	ui::gfx::oled::Canvas canvas;
	ui::gfx::oled::Geometry geometry{0, 0, 0};
	widgets::core::RepaintGate gate;
	SurfaceRole role = SurfaceRole::None;
	uint8_t index = 0;
	bool blit_pending = false;
	/// The surface's copy of the board profile's style (`SurfaceSet`'s own), made at build time so a render pass never
	/// re-indexes the profile and `set_highlighting` and `set_rounded` can restyle it.
	/// @warning The shell requires a style for every surface it renders. This is null for a
	///          surface past the end of `BoardProfile::style_by_index`; such a surface must not be
	///          rendered, and a board profile that leaves one null is a profile bug.
	const widgets::core::Style* style = nullptr;
};

/// @brief The 16 pad colours of one main-grid column pair.
///
/// Legacy order (`pad_leds.cpp` `sortLedsForCol`): column `x` rows 0..7, then column `x + 1`
/// rows 0..7.
struct ColumnPair {
	gfx::Color colours[kColumnPairLeds];
	bool operator==(const ColumnPair&) const = default;
};

/// @brief Paints a `Painted` tween's steps from what it captured when it began: an animation no blend of two grids
///        expresses (an explode, a collapse).
class TweenPainter {
public:
	virtual ~TweenPainter() = default;
	/// @brief Paint the step at @p t into @p live, which holds this tick's composed grid; the step draws over it.
	/// @param t The tween's progress, Q16: 0..65535 over its duration.
	virtual void paint(uint16_t t, ui::gfx::grid::PadGrid& live) = 0;
	/// @brief Paint the end state (legacy's progress 65536) into @p out, black first: what the fade after the tween
	///        starts from. A tween with no fade ends on its last tick's live grid instead: a host whose view changes as
	///        it ends changes it before that tick (`Shell::painted_tween_ends_at`).
	virtual void paint_end(ui::gfx::grid::PadGrid& out) = 0;
	/// @brief The tween has ended (its fade too, when it has one), on the tick's clock.
	virtual void finished(uint32_t now_ms) = 0;
};

/// @brief A grid animation the surface is playing, driven by the shell's tick rather than by the
///        control surface's own smear.
struct ActiveTween {
	enum class Kind : uint8_t { Fade, ScrollH, ScrollV, GreyOut, Painted } kind;
	uint32_t start_ms;
	uint32_t duration_ms;
	/// Meaning depends on `kind`: unused for `Fade` and `Painted`; a target scroll offset in pads for
	/// `ScrollH`/`ScrollV`; a target `Color::grey_out` proportion (the ~0..6500000 scale) for
	/// `GreyOut`. See `Shell::start_tween`'s doc for the full per-kind table.
	int32_t param;
	/// `Painted`'s painter; on a `Fade` chained after a painted tween, the painter told when the fade ends.
	TweenPainter* painter = nullptr;
	/// The step cadence, in ms; 0 takes the kind's own.
	uint32_t cadence_ms = 0;
	/// `Painted`: a fade of this many ms after it, from its end state toward the live grid; 0 for none.
	uint32_t then_fade_ms = 0;
	/// A stepped tween's (`Painted`, and a fade chained after one): when its frame was last stepped. It holds that
	/// frame until a cadence has passed, then steps to the time it is drawn and counts its next step from there, as
	/// legacy's pad timer re-armed from each of its fires.
	uint32_t step_ms = 0;

	/// @return Whether the tween steps (see `step_ms`) rather than drawing the time of each frame.
	[[nodiscard]] bool stepped() const { return kind == Kind::Painted || (kind == Kind::Fade && painter != nullptr); }
};

/// @brief The pad grid plus the send-side shadow of what was last pushed to the hardware.
///
/// `last_sent`/`sent_once` are what the legacy `sendOutMainPadColours` lacks: without them every
/// flush re-sends every column pair.
struct GridSurface {
	/// The pad framebuffer, valid once `SurfaceSet::build()` has run.
	///
	/// `ui::gfx::grid::PadGrid` has no default constructor (its dimensions are a constructor
	/// argument) and the surface pool must be constructible before the board is known, so the
	/// grid is held two-phase in an `optional` and emplaced by `build()`. Reach it through
	/// `grid()`, never through the optional.
	std::optional<ui::gfx::grid::PadGrid> grid_storage;
	widgets::core::RepaintGate gate;
	ColumnPair last_sent[kMaxColumnPairs]{};
	bool sent_once[kMaxColumnPairs]{};
	/// How many column pairs this board's grid has; indexes `last_sent`/`sent_once`.
	uint8_t pairs = 0;
	std::optional<ActiveTween> tween;
	/// Has the grid been re-rendered since the last flush? The grid-side twin of
	/// `OledSurface::blit_pending`: `Shell::render_grid` raises it and `Shell::flush`
	/// lowers it once the changed column pairs have gone out. It is deliberately *not* "some pad
	/// changed colour" -- that question is answered by diffing `last_sent`, which is the only
	/// thing that can tell a re-render that painted the same pixels from one that did not.
	bool dirty = false;
	/// The pad flashes this tick's scene renders asked for. `Shell::render_grid` hands it to each
	/// scene's root frame and `Shell::flush` sends and clears it.
	ui::widgets::grid::PadFlashList flashes;

	/// @brief The pad framebuffer.
	/// @pre `SurfaceSet::build()` has run.
	/// @return Reference to the grid.
	ui::gfx::grid::PadGrid& grid() { return *grid_storage; }
	/// @copydoc grid()
	const ui::gfx::grid::PadGrid& grid() const { return *grid_storage; }
};

/// @brief The board's indicator LEDs and knob indicators, plus their send-side shadow.
///
/// The three LED arrays are all indexed by *board LED index* -- `LedId`'s own underlying value,
/// which is the number `SurfaceSet::set_led` takes -- not by a position in `frame.entries()`:
/// `LedFrame::set` appends a newly-declared id and overwrites an already-declared one, so an
/// entry's position moves as scenes come and go and would make a useless shadow key.
struct LedSurface {
	/// This tick's composed declarations, filled by `Shell::derive_leds` through
	/// `LedCompose::compose` (`ui/shell/leds.h`).
	widgets::core::LedFrame frame;
	/// Whether board LED `i` should be lit right now: `led_is_on()` evaluated against this tick's
	/// clock, so the blink phase is resolved before the diff rather than inside it.
	std::array<bool, widgets::core::LedFrame::kMaxEntries> desired_on{};
	/// Whether anything declared board LED `i` at all this tick. An undeclared LED is not driven
	/// off -- a board LED nothing in the stack mentions is not the shell's to turn off; one the shell
	/// sent is handed back once through `SurfaceSet::release_led`.
	std::array<bool, widgets::core::LedFrame::kMaxEntries> desired_declared{};
	std::array<bool, widgets::core::LedFrame::kMaxEntries> last_on{};
	std::array<bool, widgets::core::LedFrame::kMaxEntries> sent_once{};
	widgets::core::KnobIndicator last_indicators[2]{};
	bool indicators_sent[2]{};
};

/// @brief The shell's only hardware seam: the surfaces it renders into and the sinks it flushes
///        them through.
///
/// Everything above this class works in terms of `OledSurface`/`GridSurface`/`LedSurface` and the
/// pure-virtual sinks below; `BoardSurfaceSet` binds those sinks to libdeluge and
/// `uitest::FakeSurfaceSet` binds them to recorders. No other part of the shell talks to the
/// hardware.
class SurfaceSet {
public:
	virtual ~SurfaceSet() = default;

	/// @brief The board's OLED surfaces, in libdeluge display-index order.
	/// @return A view over the built surfaces (empty on a board with no OLED).
	std::span<OledSurface> oled() { return {oled_, oled_count_}; }
	/// @brief `oled()`, read-only.
	std::span<const OledSurface> oled() const { return {oled_, oled_count_}; }
	/// @brief The surface a board profile assigned to \p r.
	/// @param r Role to look up. `SurfaceRole::None` means "no surface" and never matches, even
	///          though unassigned surfaces carry it.
	/// @return The surface, or nullptr if the board has none in that role.
	OledSurface* oled(SurfaceRole r);
	/// @brief The pad grid surface.
	GridSurface& grid() { return grid_; }
	[[nodiscard]] const GridSurface& grid() const { return grid_; }
	/// @brief Restyle every surface's menu highlighting: legacy's renderers read
	///        `FlashStorage::accessibilityMenuHighlighting` live (`HorizontalMenu::renderMenuItems` in
	///        `origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`).
	/// @param h The highlighting the card stores.
	void set_highlighting(widgets::core::Highlighting h) {
		for (uint8_t i = 0; i < oled_count_; i++) {
			styles_[i].highlighting = h;
		}
	}
	/// @brief Restyle every surface's rounded primitives: main's `Canvas::roundedCornersEnabled`, which its rounded
	///        rectangle and invert read live.
	/// @param rounded Whether `rect_rounded` and `invert_rounded` round their corners.
	void set_rounded(bool rounded) {
		for (uint8_t i = 0; i < oled_count_; i++) {
			styles_[i].rounded = rounded;
		}
	}
	/// @brief The LED/indicator surface.
	LedSurface& leds() { return leds_; }

	/// @name Sinks
	/// Implemented by the backend: libdeluge on hardware, recorders in tests.
	/// @{

	/// @brief Is panel \p index still transferring a previous blit?
	/// @param index libdeluge display index.
	/// @return True while a transfer is in flight.
	virtual bool oled_busy(uint8_t index) = 0;
	/// @brief Push a 1-bpp page-major framebuffer to panel \p index.
	/// @param index libdeluge display index.
	/// @param bytes The framebuffer, `w * h / 8` bytes.
	/// @param w Panel width in pixels.
	/// @param h Panel height in pixels.
	virtual void blit(uint8_t index, std::span<const uint8_t> bytes, uint16_t w, uint16_t h) = 0;
	/// @brief Free space, in bytes, in the control surface's bulk pad-output buffer.
	/// @return The free byte count; the flush uses it as back-pressure.
	virtual uint32_t pad_output_space() = 0;
	/// @brief Send one main-grid column pair.
	/// @param pair_index Column-pair index, `< GridSurface::pairs`.
	/// @param pair The 16 colours to send.
	virtual void send_columns(uint8_t pair_index, const ColumnPair& pair) = 0;
	/// @brief Flash one main pad once, on the control surface's own timer, without changing its
	///        colour.
	///
	/// Only main pads flash; a backend drops a flash on a sidebar column.
	/// @param x Pad column, `< main_cols`.
	/// @param y Pad row.
	/// @param colour The flash's colour code.
	virtual void flash_pad(uint8_t x, uint8_t y, ui::widgets::grid::FlashColour colour) = 0;
	/// @brief Set one indicator LED.
	/// @param board_led Board-defined LED index.
	/// @param on Whether it should be lit.
	virtual void set_led(uint8_t board_led, bool on) = 0;
	/// @brief Hand one indicator LED back to its owner: the shell sent it and nothing declares it
	///        any more.
	///
	/// The default does nothing, which leaves the LED as the shell last set it. A backend sharing
	/// the LEDs with another owner restores that owner's state here.
	/// @param board_led Board-defined LED index.
	virtual void release_led(uint8_t board_led) { (void)board_led; }

	/// @brief Light or put out an LED the board drives through a signal (`BoardProfile::signal_by_led`).
	/// @param signal The board signal. @param on Lit.
	virtual void set_signal_led(uint8_t signal, bool on) {
		(void)signal;
		(void)on;
	}
	/// @brief Set one knob indicator's per-segment levels.
	/// @param which 0 for the lower knob, 1 for the upper (matching `IndicatorId`, whose values are
	///        this index -- see the ordering note on that enum).
	/// @param indicator The levels to send.
	virtual void set_indicator(uint8_t which, const widgets::core::KnobIndicator& indicator) = 0;
	/// @return Whether another writer drew indicator @p which after `set_indicator` last did, so the shell sends its
	///         indicator again even if unchanged. False by default: the shell is the only writer.
	[[nodiscard]] virtual bool indicator_overwritten(uint8_t which) {
		(void)which;
		return false;
	}
	/// @brief Push everything queued by the calls above to the hardware.
	virtual void flush() = 0;
	/// @}

protected:
	/// @brief Size the surfaces from a board descriptor and a board profile. Called by a derived
	///        class's constructor.
	///
	/// OLED surfaces come from `display_count` (clamped to `kMaxOled`) and `displays[]`, falling
	/// back to `display_width`/`display_height` with a zero `visible_top` when `displays` is null.
	/// Each surface's `role` comes from `BoardProfile::oled_role_by_index` and its `style` from
	/// `BoardProfile::style_by_index`; a surface past the end of either span gets
	/// `SurfaceRole::None` and a null style.
	///
	/// @note Pad-grid width convention: `DelugeBoard::pad_grid_width` counts **main** columns only
	///       (16 on the Deluge -- see `deluge_board()` in `src/platform/device/src/peripherals/board.rs`) and the
	///       descriptor carries no sidebar field, so the sidebar width comes from
	///       `BoardProfile::sidebar_cols`. The grid is built as
	///       `{pad_grid_width, sidebar_cols, pad_grid_height}` and `pairs` counts pairs across the
	///       *total* width (9 on the Deluge). The profile is the authority for the sidebar.
	///
	/// @param board Board capability descriptor.
	/// @param profile Board profile; supplies the surface roles, styles and sidebar width.
	/// @pre The board's total column count fits `ui::gfx::grid::kMaxGridCols` and its row count fits
	///      `ui::gfx::grid::kMaxGridRows` (enforced by `PadGrid`'s own contract).
	/// @pre The board's total column count (`pad_grid_width + sidebar_cols`) is **even**. `pairs`
	///      is `cols() / 2` and the send path works a pair at a time (`read_column_pair`), so an
	///      odd total leaves its last column in no pair, never read and never sent -- silently, and
	///      with no diagnostic. Every board so far is even (the Deluge is 16 + 2); an odd one needs
	///      a single-column send path added here, not a rounding change.
	void build(const DelugeBoard& board, const BoardProfile& profile);

	uint8_t storage_[kMaxOled][kOledStorageBytes]{};
	/// Each surface's style, copied from the board profile so the shell can restyle it (`set_highlighting`,
	/// `set_rounded`).
	widgets::core::Style styles_[kMaxOled]{};
	OledSurface oled_[kMaxOled];
	uint8_t oled_count_ = 0;
	GridSurface grid_;
	LedSurface leds_;
};

} // namespace deluge::ui::shell
