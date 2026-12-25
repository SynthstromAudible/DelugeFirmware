#include "display.h"
#include "base/notify/message.h"
#include "deluge/deluge.h"
import deluge.ui.l10n;
#include "gui/l10n/message_text.h"
import std.compat;

deluge::hid::Display* display = nullptr;
extern "C" void displayPopup(char const* text) {
	display->displayPopup(text);
}

void consoleMessageIfAllBootedUp(deluge::base::notify::Message message) {
	consoleTextIfAllBootedUp(deluge::ui::l10n::c_str(deluge::l10n::message_string(message)));
}

extern "C" void consoleTextIfAllBootedUp(char const* text) {
	if (usbInitializationPeriodComplete()) {
		display->consoleText(text);
	}
}
