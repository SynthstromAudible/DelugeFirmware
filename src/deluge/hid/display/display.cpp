#include "display.h"
#include "base/notify/message.h"
#include "deluge/deluge.h"
#include "gui/ui/shell_host/notice_texts.h"
import std.compat;

deluge::hid::Display* display = nullptr;
extern "C" void displayPopup(char const* text) {
	display->displayPopup(text);
}

void consoleMessageIfAllBootedUp(deluge::base::notify::Message message) {
	consoleTextIfAllBootedUp(deluge::gui::shell_host::messageText(message));
}

extern "C" void consoleTextIfAllBootedUp(char const* text) {
	if (usbInitializationPeriodComplete()) {
		display->consoleText(text);
	}
}
