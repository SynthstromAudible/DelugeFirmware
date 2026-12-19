#pragma once
import std.compat;

import deluge.ui.gfx.oled.font;

namespace deluge::ui::widgets::core {
using gfx::oled::kTextBigSizeY;
using gfx::oled::kTextHugeSizeY;
using gfx::oled::kTextHugeSpacingX;
using gfx::oled::kTextSpacingX;
using gfx::oled::kTextSpacingY;
using gfx::oled::kTextTitleSizeY;
using gfx::oled::kTextTitleSpacingX;

// Text metrics the gfx font tables do not carry, reproduced from the legacy
// definitions_cxx.hpp so the FontId tables in ui/widgets/oled/text.cpp can name every arm rather than
// spelling a number.
constexpr int32_t kTextSmallSpacingX = 4; ///< Legacy value: definitions_cxx.hpp's 5px font textWidth.
constexpr int32_t kTextSmallSizeY = 5;    ///< Legacy value: definitions_cxx.hpp's 5px font textHeight.
constexpr int32_t kTextBigSpacingX = 11;  ///< Legacy value: definitions_cxx.hpp's 13px font textWidth.

constexpr int32_t kSubmenuIconSpacingX = 7;
constexpr int32_t kScrollTime = 400;            // ms pause at each end of a scrolling label
constexpr int32_t kScrollStepForwardMs = 15;    // legacy: 15 ms per pixel forwards
constexpr int32_t kScrollStepBackMs = 5;        // 5 ms per pixel back
constexpr int32_t kFlashTime = 110;             // blink half-period
constexpr int32_t kInitialFlashTime = 250;      // a blink's first lit stretch (`blinkLed`)
constexpr int32_t kFastFlashTime = 60;          // a fast blink's half-period (`blinkLed`'s `blinkingType` 1)
constexpr int32_t kSampleMarkerBlinkTime = 200; // a sample marker's blink half-period, in ms
constexpr int32_t kHorizontalSlotYOffset = 2;
constexpr int32_t kMenuBaseY48 = 14; // list top for a 48-row panel (+ visible_top)
constexpr int32_t kMenuBaseY64 = 15;
/// The horizontal menu's box top (+ visible_top).
///
/// @note Deliberately distinct from kMenuBaseY48/64 above, which are the *list* constants. Legacy hard-codes this one
///       as a literal `14 + OLED_MAIN_TOPMOST_PIXEL` (`HorizontalMenu::renderMenuItems`) with no panel-height branch,
///       so it is 14 on every geometry, whereas the list top (`MenuItem::drawItemsForOled`
///       (`origin/main:src/deluge/gui/menu_item/menu_item.cpp`)) picks 14 or 15 depending on panel height. The two
///       coincide on the shipped 48-row panel and diverge by one row on a 64-row one; `columns` follows this constant,
///       `list`/`menu_rect` the pair above.
constexpr int32_t kHorizontalMenuBaseY = 14;
constexpr int32_t kTitleY = 1; // title baseline offset (+ visible_top)
/// Top row of a `title_badge` icon -- `OLED_MAIN_TOPMOST_PIXEL + 1` (the `lockIcon` draw in main's
/// `SampleMarkerEditor::renderOLED`, `origin/main:src/deluge/gui/ui/sample_marker_editor.cpp`), i.e. the same row the
/// title's own glyphs start on.
constexpr int32_t kTitleBadgeY = 1;
constexpr int32_t kTitleSeparatorY = 12; // (+ visible_top)
constexpr int32_t kPopupMargin = 12;     // legacy doubleMargin
constexpr int32_t kPopupMaxCharsPerLine = 19;
constexpr int32_t kValueY = 18; // huge-font value baseline (+ visible_top)
/// `SyncLevel::drawPixelsForOled`'s baseline (`origin/main:src/deluge/gui/menu_item/sync_level.cpp`): 2px below
/// `kValueY`, and in the smaller "Big" font (`MetricBold13`, `kTextBigSpacingX`/`kTextBigSizeY`),
/// not the huge one `show_int`/`show_decimal` draw with -- legacy's own choice, presumably
/// because a note-length string ("128TH-NOTES-TPLTS") is far wider than a handful of digits ever
/// gets, and the huge font would run it off a 128px panel.
constexpr int32_t kSyncValueY = 20; // big-font value baseline (+ visible_top)
/// `IntegerContinuous::drawPixelsForOled`'s baseline (`origin/main:src/deluge/gui/menu_item/integer.cpp`), in the Big
/// font over the value bar `Number::drawHorizontalBar(35, 10)` draws.
constexpr int32_t kContinuousValueY = 15; // big-font value baseline (+ visible_top)
/// The same screen on a 64-row panel (`IntegerContinuous::drawPixelsForOled`'s `drawInteger(13, 15, 20)`), in the huge
/// face: legacy's height 15 has no font of its own.
constexpr int32_t kContinuousValueY64 = 20; // huge-font value baseline (+ visible_top)
/// The battery/firmware-version readout's baseline (`nodes::battery_level`/`firmware_version`'s `CustomItem`s):
/// `firmware::Version`/`battery::Level::drawPixelsForOled` (`origin/main:src/deluge/gui/menu_item/firmware/version.h`,
/// `origin/main:src/deluge/gui/menu_item/battery/level.h`) both call
/// `drawStringCentredShrinkIfNecessary(str, 22, 18, 20)` -- a literal canvas y of 22, NOT
/// `18 + OLED_MAIN_TOPMOST_PIXEL` the way `kValueY`'s own legacy call spells its baseline
/// (`Integer::drawPixelsForOled`, `origin/main:src/deluge/gui/menu_item/integer.cpp`). `OLED_MAIN_TOPMOST_PIXEL` is 5
/// (`board_config.h`), so the "+ visible_top" value that reproduces canvas y = 22 on the shipped panel is 22 - 5 = 17,
/// not `kValueY`'s 18.
constexpr int32_t kReadoutValueY = 17; // huge-font value baseline (+ visible_top)

/// @brief The `midi::Command` learn readout's first text row (+ visible_top), per panel height.
///
/// `midi::Command::drawPixelsForOled` (`origin/main:src/deluge/gui/menu_item/midi/command.cpp`) starts at a literal
/// canvas `yPixel = 20` and steps by `kTextSpacingY`. Note the literal: unlike
/// `MenuItem::drawItemsForOled` (`origin/main:src/deluge/gui/menu_item/menu_item.cpp`), it does **not** add
/// `OLED_MAIN_TOPMOST_PIXEL`, so 20 is an absolute canvas row on every panel.
///
/// A frame's origin already carries `visible_top`, so the local row is `20 - visible_top` -- and
/// `visible_top` is a per-*board* number, not a constant: 5 on the shipped 48-row panel
/// (`kDisplays` in `ui/shell/profiles/deluge.cpp`) and 0 on a 64-row one. One value cannot serve both, which is
/// exactly why `kMenuBaseY48/64` and `kOutputTypeY48/64` above are pairs; this is the third.
/// @{
constexpr int32_t kMidiCommandRowY48 = 15; // 20 - 5
constexpr int32_t kMidiCommandRowY64 = 20; // 20 - 0
/// @}

/// @brief Lay a row out one pixel higher when drawing `FontId::Apple7` where legacy drew the
///        Apple face at `kTextSizeYUpdated` (7).
///
/// The Apple ][ face has two legacy heights that are *not* interchangeable (`text_height_of`
/// above): `font_for_text_height` returns `kApple7` for heights 7-8 and `kApple7Up` for 9, and
/// `kApple7Up` draws the same glyphs one row lower (`deluge.ui.gfx.oled.font`'s `Font::y_adjust`).
/// `FontId::Apple7` -- the only Apple enumerator this toolkit has, and what every `Style::row_font`
/// is set to -- means the height-9 one. So a port of a legacy call site that passed
/// `kTextSizeYUpdated` lands one row low unless its rect is laid one row high; this is that row.
///
/// **Caller-side on purpose.** It must not move into `text()`/`scroll_text()`: those draw what the
/// `FontId` says and cannot know which of the two legacy heights the caller is reproducing. Named
/// here rather than left as a `-1` at one call site because `kTextSizeYUpdated` appears at 29
/// legacy call sites across five files, each of which would otherwise rediscover it through a
/// one-row-wrong golden.
constexpr int32_t kApple7Height7YAdjust = -1;
constexpr int32_t kHorizontalBoxHeight = 25;

/// @brief Output type/name label baselines (+ visible_top).
///
/// Reproduces main's `View::drawOutputNameFromDetails`'s `#if OLED_MAIN_HEIGHT_PIXELS == 64` branches as
/// values rather than a preprocessor fork. Legacy's numbers are all `OLED_MAIN_TOPMOST_PIXEL + n`,
/// and the frame's origin already carries that term, so `n` is what survives.
///
/// @note Deliberately *not* derived from Style::title_height: legacy's numbers are neither
///       title_height nor a multiple of row_height, and rounding them into the style would move
///       pixels.
constexpr int32_t kOutputTypeY48 = 3;
constexpr int32_t kOutputTypeY64 = 12;
constexpr int32_t kOutputNameY48 = 17;
constexpr int32_t kOutputNameY64 = 30;

/// @brief Loading-animation timing.
///
/// Reproduces legacy's `updateWorkingAnimation` intervals: the step between animation frames, and
/// the pause both before the sequence starts and after it completes a cycle.
constexpr int32_t kWorkingStepMs = 70;
constexpr int32_t kWorkingPauseMs = 350;

/// @brief Convert a FontId to the legacy `textHeight` value it was selected by.
///
/// This is the number every gfx metric call (char_width_px, char_spacing_px, string_width_px,
/// font_for_text_height) is keyed on.
///
/// Lives here, in ui-core, rather than in `ui/widgets/oled/text.h` (where `text_height_for` declares the
/// same mapping and forwards to this) because `ui/widgets/core/text_wrap.cpp` measures text and ui-core
/// cannot include ui-oled. One definition, two layers.
///
/// @note Not always the number of rows the glyphs occupy: MetricBold9 is selected by height 10
///       (kTextTitleSizeY) but draws 9 rows, the tenth being the gap under the line.
/// @note `Apple7` is 9 (kTextSpacingY), not 7. The Apple ][ face has two legacy heights that are
///       NOT interchangeable: `font_for_text_height` returns `kApple7` for heights 7-8 and
///       `kApple7Up` for 9, and `kApple7Up` draws the same glyphs one row lower. Height 9 is the
///       dominant legacy call shape, so it is the one FontId::Apple7 means.
/// @param font Font to look up.
/// @return The legacy textHeight value.
constexpr int32_t text_height_of(gfx::oled::FontId font) {
	switch (font) {
	case gfx::oled::FontId::Px5:
		return kTextSmallSizeY; // 5
	case gfx::oled::FontId::Apple7:
		return kTextSpacingY; // 9
	case gfx::oled::FontId::MetricBold9:
		return kTextTitleSizeY; // 10
	case gfx::oled::FontId::MetricBold13:
		return kTextBigSizeY; // 13
	case gfx::oled::FontId::MetricBold20:
	default:
		return kTextHugeSizeY; // 20
	}
}
} // namespace deluge::ui::widgets::core
