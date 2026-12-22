#pragma once

/// @file
/// @brief A MIDI CC's name as the screen shows it: the words for the CCs with their own, the user's name for a CC
///        the device has one for, else "CC <n>".

#include <etl/string.h>

import std.compat;

namespace deluge::gui::shell_host {

/// @brief Append the name the screen shows for @p cc.
/// @param buffer    The text to append to.
/// @param cc        The engine's CC number: a real CC, or one of the sentinels for none, pitch bend, channel pressure
///                  and the mod wheel.
/// @param user_name The name the user gave @p cc on the instrument, empty when there is none (and for a sentinel).
/// @return Whether the name appended is the user's own.
bool append_cc_name(etl::istring& buffer, int32_t cc, std::string_view user_name);

} // namespace deluge::gui::shell_host
