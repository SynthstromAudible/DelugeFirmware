#include "display.h"
#include "deluge/deluge.h"
import std.compat;

deluge::hid::Display* display = nullptr;
extern "C" void displayPopup(char const* text) {
	display->displayPopup(text);
}

extern "C" void consoleTextIfAllBootedUp(char const* text) {
	if (usbInitializationPeriodComplete()) {
		display->consoleText(text);
	}
}
