// What the tests built on the firmware (this directory) read of it in place of its display.
#pragma once
#include "definitions_cxx.hpp"
#include <cstdint>

namespace firmware_host {
// The last error the firmware showed, which a test resets.
Error& shownError();
// How many notifications the firmware has shown, e.g. a horizontal menu's of the value an edit set.
int32_t& notificationsShown();
} // namespace firmware_host
