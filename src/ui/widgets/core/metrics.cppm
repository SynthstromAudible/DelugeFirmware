export module deluge.ui.widgets.core.metrics;
import std.compat;
import deluge.ui.gfx.oled.font;

export namespace deluge::ui::widgets::core {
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
inline constexpr int32_t kTextSmallSpacingX = 4; ///< Legacy value: definitions_cxx.hpp's 5px font textWidth.
inline constexpr int32_t kTextSmallSizeY = 5;    ///< Legacy value: definitions_cxx.hpp's 5px font textHeight.
inline constexpr int32_t kTextBigSpacingX = 11;  ///< Legacy value: definitions_cxx.hpp's 13px font textWidth.

inline constexpr int32_t kSubmenuIconSpacingX = 7;
inline constexpr int32_t kScrollTime = 400;            // ms pause at each end of a scrolling label
inline constexpr int32_t kScrollStepForwardMs = 15;    // legacy: 15 ms per pixel forwards
inline constexpr int32_t kScrollStepBackMs = 5;        // 5 ms per pixel back
inline constexpr int32_t kFlashTime = 110;             // blink half-period
inline constexpr int32_t kInitialFlashTime = 250;      // a blink's first lit stretch (`blinkLed`)
inline constexpr int32_t kFastFlashTime = 60;          // a fast blink's half-period (`blinkLed`'s `blinkingType` 1)
inline constexpr int32_t kSampleMarkerBlinkTime = 200; // a sample marker's blink half-period, in ms
inline constexpr int32_t kHorizontalSlotYOffset = 2;
inline constexpr int32_t kMenuBaseY48 = 14; // list top for a 48-row panel (+ visible_top)
inline constexpr int32_t kMenuBaseY64 = 15;
/// The horizontal menu's box top (+ visible_top).
///
/// @note Deliberately distinct from kMenuBaseY48/64 above, which are the *list* constants. Legacy hard-codes this one
///       as a literal `14 + OLED_MAIN_TOPMOST_PIXEL` (`HorizontalMenu::renderMenuItems`) with no panel-height branch,
///       so it is 14 on every geometry, whereas the list top (`MenuItem::drawItemsForOled`
///       (`origin/main:src/deluge/gui/menu_item/menu_item.cpp`)) picks 14 or 15 depending on panel height. The two
///       coincide on the shipped 48-row panel and diverge by one row on a 64-row one; `columns` follows this constant,
///       `list`/`menu_rect` the pair above.
inline constexpr int32_t kHorizontalMenuBaseY = 14;
inline constexpr int32_t kTitleY = 1; // title baseline offset (+ visible_top)
/// Top row of a `title_badge` icon -- `OLED_MAIN_TOPMOST_PIXEL + 1` (the `lockIcon` draw in main's
/// `SampleMarkerEditor::renderOLED`, `origin/main:src/deluge/gui/ui/sample_marker_editor.cpp`), i.e. the same row the
/// title's own glyphs start on.
inline constexpr int32_t kTitleBadgeY = 1;
inline constexpr int32_t kTitleSeparatorY = 12; // (+ visible_top)
inline constexpr int32_t kPopupMargin = 12;     // legacy doubleMargin
inline constexpr int32_t kPopupMaxCharsPerLine = 19;
inline constexpr int32_t kValueY = 18; // huge-font value baseline (+ visible_top)
/// `SyncLevel::drawPixelsForOled`'s baseline (`origin/main:src/deluge/gui/menu_item/sync_level.cpp`): 2px below
/// `kValueY`, and in the smaller "Big" font (`MetricBold13`, `kTextBigSpacingX`/`kTextBigSizeY`),
/// not the huge one `show_int`/`show_decimal` draw with -- legacy's own choice, presumably
/// because a note-length string ("128TH-NOTES-TPLTS") is far wider than a handful of digits ever
/// gets, and the huge font would run it off a 128px panel.
inline constexpr int32_t kSyncValueY = 20; // big-font value baseline (+ visible_top)
/// `IntegerContinuous::drawPixelsForOled`'s baseline (`origin/main:src/deluge/gui/menu_item/integer.cpp`), in the Big
/// font over the value bar `Number::drawHorizontalBar(35, 10)` draws.
inline constexpr int32_t kContinuousValueY = 15; // big-font value baseline (+ visible_top)
/// The same screen on a 64-row panel (`IntegerContinuous::drawPixelsForOled`'s `drawInteger(13, 15, 20)`), in the huge
/// face: legacy's height 15 has no font of its own.
inline constexpr int32_t kContinuousValueY64 = 20; // huge-font value baseline (+ visible_top)
/// The battery/firmware-version readout's baseline (`nodes::battery_level`/`firmware_version`'s `CustomItem`s):
/// `firmware::Version`/`battery::Level::drawPixelsForOled` (`origin/main:src/deluge/gui/menu_item/firmware/version.h`,
/// `origin/main:src/deluge/gui/menu_item/battery/level.h`) both call
/// `drawStringCentredShrinkIfNecessary(str, 22, 18, 20)` -- a literal canvas y of 22, NOT
/// `18 + OLED_MAIN_TOPMOST_PIXEL` the way `kValueY`'s own legacy call spells its baseline
/// (`Integer::drawPixelsForOled`, `origin/main:src/deluge/gui/menu_item/integer.cpp`). `OLED_MAIN_TOPMOST_PIXEL` is 5
/// (`board_config.h`), so the "+ visible_top" value that reproduces canvas y = 22 on the shipped panel is 22 - 5 = 17,
/// not `kValueY`'s 18.
inline constexpr int32_t kReadoutValueY = 17; // huge-font value baseline (+ visible_top)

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
inline constexpr int32_t kMidiCommandRowY48 = 15; // 20 - 5
inline constexpr int32_t kMidiCommandRowY64 = 20; // 20 - 0
/// @}

inline constexpr int32_t kHorizontalBoxHeight = 25;

/// @brief Output type/name label baselines (+ visible_top).
///
/// Reproduces main's `View::drawOutputNameFromDetails`'s `#if OLED_MAIN_HEIGHT_PIXELS == 64` branches as
/// values rather than a preprocessor fork. Legacy's numbers are all `OLED_MAIN_TOPMOST_PIXEL + n`,
/// and the frame's origin already carries that term, so `n` is what survives.
///
/// @note Deliberately *not* derived from Style::title_height: legacy's numbers are neither
///       title_height nor a multiple of row_height, and rounding them into the style would move
///       pixels.
inline constexpr int32_t kOutputTypeY48 = 3;
inline constexpr int32_t kOutputTypeY64 = 12;
inline constexpr int32_t kOutputNameY48 = 17;
inline constexpr int32_t kOutputNameY64 = 30;

/// @brief Loading-animation timing.
///
/// Reproduces legacy's `updateWorkingAnimation` intervals: the step between animation frames, and
/// the pause both before the sequence starts and after it completes a cycle.
inline constexpr int32_t kWorkingStepMs = 70;
inline constexpr int32_t kWorkingPauseMs = 350;

} // namespace deluge::ui::widgets::core
