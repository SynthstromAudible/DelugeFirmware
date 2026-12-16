// The firmware's OLED (hid/display/oled.cpp) and its popup, which shows one message at a time.
#include "CppUTest/TestHarness.h"
#include "definitions_cxx.hpp"
#include "hid/display/oled.h"

TEST_GROUP(OledPopupTests){};

// An error shown just before a load stays showing through the load's loading animation, as on the seven-segment
// display, where the animation is a layer over it. A sound whose file has more patch cables than it can hold shows too
// many patch cables as its cables are read, before the preset browser's loading animation. With nothing showing, the
// animation shows, and removing it leaves nothing.
TEST(OledPopupTests, AnErrorShownBeforeTheLoadingAnimationStaysShowing) {
	deluge::hid::display::OLED oled;
	oled.displayLoadingAnimationText("Loading", false, true);
	CHECK(deluge::hid::display::OLED::isWorkingAnimationPresent());
	oled.removeLoadingAnimation();
	CHECK_FALSE(oled.hasPopup());

	oled.displayError(Error::TOO_MANY_PATCH_CABLES);
	CHECK(oled.hasPopupOfType(PopupType::GENERAL));
	oled.displayLoadingAnimationText("Loading", false, true);
	oled.removeLoadingAnimation();
	CHECK(oled.hasPopupOfType(PopupType::GENERAL));
	oled.cancelPopup();
}
