/// @file
/// @brief The legacy OLED's popup, which shows one message at a time, and the working animation, which is a popup of
///        its own: an error shown before a load's animation must outlast it (main #5456).

#include "definitions_cxx.hpp"
#include "hid/display/display.h"
#include "hid/display/oled.h"

#include "cppspec.hpp"

#include "support/spec_main.h"

// clang-format off
describe oled_popup_spec_body("hid::display::OLED's popup under the working animation", $ {
	// A sound whose file holds more patch cables than it can shows an error as its cables are read, before
	// the preset browser's loading animation. On the seven-segment display the animation is a layer over the error; on
	// the OLED the animation would replace it, and its removal take it away.
	it("keeps an error shown before the loading animation through it, and shows the animation over nothing", _ {
		deluge::hid::display::OLED oled;
		deluge::hid::display::OLED::popup.clear();
		deluge::hid::Display* const before = display;
		display = &oled;

		oled.displayLoadingAnimationText("Loading", false, true);
		expect(deluge::hid::display::OLED::isWorkingAnimationPresent()).to_equal(true);
		oled.removeLoadingAnimation();
		expect(oled.hasPopup()).to_equal(false);

		oled.displayError(Error::FILE_CORRUPTED); // any error shows the same way
		expect(oled.hasPopupOfType(PopupType::GENERAL)).to_equal(true);
		oled.displayLoadingAnimationText("Loading", false, true);
		oled.removeLoadingAnimation();
		expect(oled.hasPopupOfType(PopupType::GENERAL)).to_equal(true);

		oled.cancelPopup();
		display = before;
	});
});
// clang-format on

DELUGE_SPEC(oled_popup_spec, oled_popup_spec_body)
