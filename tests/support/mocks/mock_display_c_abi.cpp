// The display's C popup entry point, forwarding to `display` (mock_display.cpp), for a spec binary whose code reaches
// it.
#include "hid/display/display.h"

extern "C" void displayPopup(char const* text) {
	display->displayPopup(text);
}
