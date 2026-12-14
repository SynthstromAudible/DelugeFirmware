// What the tests built on the firmware (this directory) read of it in place of its display.
#pragma once
#include "definitions_cxx.hpp"
#include <cstdint>
#include <string>

namespace firmware_host {
// The last error the firmware showed, which a test resets.
Error& shownError();
// How many notifications the firmware has shown, e.g. a horizontal menu's of the value an edit set.
int32_t& notificationsShown();
// The last text the firmware showed as its console's, e.g. "Clip multiplied", which a test resets.
std::string& consoleTextShown();
// The text of the last popup the firmware showed, e.g. the scroll position, which a test resets.
std::string& popupTextShown();
} // namespace firmware_host
