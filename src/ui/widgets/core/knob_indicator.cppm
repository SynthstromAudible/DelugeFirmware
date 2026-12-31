module;
/// @file
/// @brief The gold knobs' 4-LED indicator column: one knob position in, four segment brightnesses
///        out.

export module deluge.ui.widgets.core.knob_indicator;
import std.compat;
export import deluge.ui.widgets.core.led_frame;

export namespace deluge::ui::widgets::core {

/// @brief Turn one knob's level into the four segment brightnesses its indicator column shows.
///
/// The port of the brightness half of
/// `indicator_leds::actuallySetKnobIndicatorLevel` (`origin/main:src/deluge/hid/led/indicator_leds.h`)
/// (`origin/main:src/deluge/hid/led/indicator_leds.cpp`) together with the two helpers it calls,
/// `getBipolarBrightnessOutputValue` and `getBrightnessOutputValue`. Everything else in that legacy function is state
/// the port does not have here -- the "unchanged, so skip" cache (`knobIndicatorLevels`/`knobIndicatorBipolar`), the
/// metering timer (`setKnobIndicatorLevel`) and the blink override (the `levelIndicatorBlinkOn` branch) -- because an
/// `LedFrame` is redeclared from scratch every tick and the caller owns the blink phase (`KnobIndicatorBlink` below).
///
/// It lives in `src/ui/` rather than in the service that calls it because it is pure display
/// arithmetic over no model at all, which is exactly the split `scenes-no-frame-primitives`
/// (`scripts/check_layer_rules.py`) asks for: the scene decides *what level*, the toolkit decides
/// *what the column looks like*.
///
/// @param level   Legacy's `level`, "out of 128" -- and, as in legacy, a `uint8_t`: the parameter
///                is declared `uint8_t` by `setKnobIndicatorLevel` (`origin/main:src/deluge/hid/led/indicator_leds.h`),
///                so a caller's wider `knobPos` is truncated before any of this arithmetic runs, and the port must
///                truncate at the same place to agree.
/// @param bipolar Legacy's `isBipolar`: the column reads outward from the middle rather than up
///                from the bottom, so `level - 64` is a signed deflection.
/// @return The four brightnesses, index 0 first, in `deluge_control_set_indicator`'s own order.
KnobIndicator knob_indicator_levels(uint8_t level, bool bipolar);

/// @brief How long `indicator_leds::blinkKnobIndicator` (`origin/main:src/deluge/hid/led/indicator_leds.h`) blinks an
///        indicator for, in milliseconds.
///
/// `blinkKnobIndicator` (`origin/main:src/deluge/hid/led/indicator_leds.cpp`) sets `levelIndicatorBlinksLeft = 26` and
/// `blinkKnobIndicatorLevelTimeout` re-arms a 20 ms timer until the counter runs out,
/// so the blink lasts 26 half-periods of 20 ms.
inline constexpr uint32_t kKnobIndicatorBlinkHalfMs = 20;
/// @brief The number of half-periods `blinkKnobIndicator` runs for
/// (`origin/main:src/deluge/hid/led/indicator_leds.cpp`).
inline constexpr uint32_t kKnobIndicatorBlinkHalves = 26;
/// @brief Total blink duration, `kKnobIndicatorBlinkHalves * kKnobIndicatorBlinkHalfMs`.
inline constexpr uint32_t kKnobIndicatorBlinkMs = kKnobIndicatorBlinkHalves * kKnobIndicatorBlinkHalfMs;

/// @brief One frame of `blinkKnobIndicator`'s flash, as a pure function of elapsed time.
///
/// Legacy drives this from a `TimerName::LEVEL_INDICATOR_BLINK` (`origin/main:src/deluge/gui/ui_timer_manager.h`)
/// callback that alternates `setKnobIndicatorLevel(which, blinkOn ? 64 : 0, blinkOn ? bipolar : false)` and then flips
/// `levelIndicatorBlinkOn` (`blinkKnobIndicatorLevelTimeout`, `origin/main:src/deluge/hid/led/indicator_leds.cpp`);
/// `levelIndicatorBlinkOn` starts **false**, so the first half-period is the dark one. On the lit
/// half of a *bipolar* blink, `actuallySetKnobIndicatorLevel`'s own override lights the two middle
/// segments outright rather than computing a brightness, which is why this cannot be
/// spelled as two calls to `knob_indicator_levels`.
///
/// @param elapsed_ms Milliseconds since the blink began.
/// @param bipolar    The `isBipolar` `blinkKnobIndicator` was given.
/// @return The column for this instant.
KnobIndicator knob_indicator_blink(uint32_t elapsed_ms, bool bipolar);

} // namespace deluge::ui::widgets::core
