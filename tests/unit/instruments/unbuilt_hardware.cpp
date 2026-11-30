// Firmware the instrument tests refer to and don't build. The hardware: LEDs, pads, the display, the allocator's fast
// paths. Each function here has the firmware's signature and fails the test which calls it (unbuilt.h).
#include "OSLikeStuff/scheduler_api.h"
#include "drivers/usb/usb_audio.h"
#include "hid/buttons.h"
#include "hid/display/oled.h"
#include "hid/display/screensaver.h"
#include "hid/hid_sysex.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "memory/general_memory_allocator.h"
#include "unbuilt.h"

// The firmware's C headers, which its C++ files include this way.
extern "C" {
#include "RZA1/gpio/gpio.h"
#include "RZA1/oled/oled_low_level.h"
#include "drivers/ssi/ssi.h"
#include "drivers/uart/uart.h"
}

// NOLINTBEGIN(readability-convert-member-functions-to-static,readability-make-member-function-const)
void* allocLowSpeed(uint32_t /*requiredSize*/, void* /*thingNotToStealFrom*/) {
	unbuiltFirmware();
}
void* allocMaxSpeed(uint32_t /*requiredSize*/, void* /*thingNotToStealFrom*/) {
	unbuiltFirmware();
}
void GeneralMemoryAllocator::checkStack(char const* /*caller*/) {
	unbuiltFirmware();
}
void GeneralMemoryAllocator::deallocExternal(void* /*address*/) {
	unbuiltFirmware();
}
namespace Buttons {
void commandToggleShift(bool /*on*/) {
	unbuiltFirmware();
}
bool isButtonPressed(deluge::hid::Button /*b*/) {
	unbuiltFirmware();
}
} // namespace Buttons
namespace HIDSysex {
void sendDisplayIfChanged() {
	unbuiltFirmware();
}
} // namespace HIDSysex
namespace PadLEDs {
void clearTickSquares(bool /*shouldSend*/) {
	unbuiltFirmware();
}
void reassessGreyout(bool /*doInstantly*/) {
	unbuiltFirmware();
}
void timerRoutine() {
	unbuiltFirmware();
}
} // namespace PadLEDs
namespace deluge::hid {
void display::OLED::consoleTimerEvent() {
	unbuiltFirmware();
}
bool display::OLED::isPermanentPopupPresent() {
	unbuiltFirmware();
}
void display::OLED::scrollingAndBlinkingTimerEvent() {
	unbuiltFirmware();
}
void display::Screensaver::timerEvent() {
	unbuiltFirmware();
}
} // namespace deluge::hid
namespace indicator_leds {
void blinkKnobIndicatorLevelTimeout() {
	unbuiltFirmware();
}
void blinkLed(LED /*led*/, uint8_t /*numBlinks*/, uint8_t /*blinkingType*/, bool /*initialState*/) {
	unbuiltFirmware();
}
void ledBlinkTimeout(uint8_t /*blinkingType*/, bool /*forceRestart*/, bool /*resetToState*/) {
	unbuiltFirmware();
}
void setKnobIndicatorLevel(uint8_t /*whichKnob*/, uint8_t /*level*/, bool /*isBipolar*/) {
	unbuiltFirmware();
}
void setLedState(LED /*led*/, bool /*newState*/, bool /*allowContinuedBlinking*/) {
	unbuiltFirmware();
}
} // namespace indicator_leds
namespace deluge::hid::display {
void OLED::removePopup() {
	unbuiltFirmware();
}
} // namespace deluge::hid::display
namespace deluge::usb_audio {
uint8_t resolveInput(uint8_t /*input*/) {
	unbuiltFirmware();
}
} // namespace deluge::usb_audio
// The firmware's 100 ms housekeeping, which its start-up file defines and the UI's timers call.
void inputRoutine() {
	unbuiltFirmware();
}
void batteryLEDBlink() {
	unbuiltFirmware();
}
extern "C" {
int32_t* getRxBufferEnd() {
	unbuiltFirmware();
}
uint32_t getSystemTicks() {
	unbuiltFirmware();
}
void oledRoutine() {
	unbuiltFirmware();
}
void setOutputState(uint8_t /*p*/, uint8_t /*q*/, uint16_t /*state*/) {
	unbuiltFirmware();
}
void uartFlushIfNotSending(int32_t /*item*/) {
	unbuiltFirmware();
}
int32_t uartGetTxBufferSpace(int32_t /*item*/) {
	unbuiltFirmware();
}
}
// NOLINTEND(readability-convert-member-functions-to-static,readability-make-member-function-const)
