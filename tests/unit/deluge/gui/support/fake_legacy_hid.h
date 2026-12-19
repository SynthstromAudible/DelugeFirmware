#pragma once

#include <array>
#include <cstdint>
#include <utility>
#include <vector>

import deluge.ui.gfx.color;

/// @brief Test doubles for the legacy HID globals `GuestSurfaceSet` writes through.
///
/// The host spec suite deliberately never builds legacy's `deluge_app` closure (see the long note in
/// `tests/trees/host/CMakeLists.txt`), so `hid/display/oled.cpp`, `hid/led/pad_leds.cpp` and
/// `hid/led/indicator_leds.cpp` are not linked here. What IS linked -- and what the guest actually talks to -- is the
/// handful of symbols those files define, so `tests/unit/deluge/gui/support/fake_legacy_hid.cpp` defines those symbols
/// itself: the real `OLED::main` and `PadLEDs::image` buffer types, at their real sizes, with recorders standing in for
/// the three functions that would drive hardware.
///
/// That makes the buffers a genuine sentinel: a spec writes colours through the shell's surface and
/// reads them back out of the legacy buffer, which nothing in the shell can see or touch.
namespace fakelegacy {

/// @brief One recorded `PadLEDs::sortLedsForCol` call.
struct ColumnSend {
	int32_t x; ///< The column index legacy was asked to send (always even).
};

/// @brief One recorded `indicator_leds::setLedState` call.
struct LedWrite {
	uint8_t led; ///< `indicator_leds::LED`'s underlying value.
	bool on;
};

/// @brief One recorded `deluge_control_flash_pad` / `deluge_control_flash_pad_colour` call.
struct PadFlash {
	uint8_t idx;    ///< `y + x * kDisplayHeight`, `PadLEDs::flashMainPad`'s index.
	int32_t colour; ///< 0 for `deluge_control_flash_pad`, else the colour index passed.
};

/// @brief One recorded `deluge_control_set_indicator` call.
struct IndicatorWrite {
	uint8_t which;
	uint8_t levels[4];
	uint8_t count;
};

/// @name Recorders
/// @{
extern std::vector<ColumnSend> column_sends;
extern std::vector<LedWrite> led_writes;
extern std::vector<IndicatorWrite> indicator_writes;
/// Which knob indicators the guest has handed over from legacy (`indicator_leds::handOverKnobIndicator`).
extern std::array<bool, 2> indicator_handed_over;
extern std::vector<std::pair<uint8_t, std::vector<deluge::ui::gfx::Color>>> raw_pad_column_writes;
extern int control_flushes;
/// Every pad flash, in order.
extern std::vector<PadFlash> pad_flashes;
/// How many times `PadLEDs::reassessGreyout()` was called.
extern int greyout_reassessments;
/// How many of those asked for the greyout at once (`doInstantly`).
extern int instant_greyout_reassessments;
/// How many times a fake `OLED::sendMainImage()` found legacy's dirty flag raised.
extern int oled_frames_marked;
/// How many times `OLED::stopScrollingAnimation` ran.
extern int oled_scrolling_stops;
/// @}

/// @brief Which LEDs the fake `indicator_leds::getLedBlinkerIndex` reports a legacy blinker on,
///        by `indicator_leds::LED` value.
extern bool led_blinking[64];

/// @brief What `deluge_control_pad_output_space()` reports. Large by default: no back-pressure.
extern uint32_t pad_output_space;

/// @brief Clear every recorder and every legacy buffer, and lower the OLED dirty flag.
void reset();

/// @brief Run the fake `OLED::sendMainImage()` and report whether it found a frame to send.
///
/// This is how a spec observes `OLED::markChanged()`: `needsSending` is a private static of `OLED`, so nothing outside
/// the class may read it -- but `sendMainImage()` is a declared static member of `OLED`, and the fake's *definition* of
/// it therefore may. It consumes the flag exactly as the real one does (`OLED::sendMainImage` in
/// `hid/display/oled.cpp`, which returns early when `needsSending` is down and lowers it after the send).
/// @return True if the dirty flag was raised (and it is now lowered).
bool consume_oled_frame();

/// @brief Is the OLED dirty flag currently raised, without consuming it?
bool oled_marked();

} // namespace fakelegacy
