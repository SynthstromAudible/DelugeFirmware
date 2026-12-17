#pragma once

/// @file
/// @brief The host's `AutomationFacts` and `AutomationSelection`: the automation view's reads by address over the
///        current song, and its param selection through the menu glue's.
///
/// A lane is read as the view reads it: by its address exactly (never the take the arrangement records into), a MIDI
/// CC or expression lane made where missing, and each column's value at the column's middle. The lane's stored word
/// (Q31, Q30 for a cable's depth) is converted here, through the param's knob mapping, to the display
/// position the port answers (an integer, the knob position plus 64). Nothing on the column reads divides: the window's
/// positions are sums and shifts, and a triplets view's divides through the FPU (`base::divide`).

#include <cstdint>

namespace deluge::ui::scenes::bind {
class AutomationArrangement;
class AutomationFacts;
class AutomationSelection;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief The automation view's reads by address (`shell_host/automation_facts.cpp`).
[[nodiscard]] const deluge::ui::scenes::bind::AutomationFacts& automation_facts();

/// @brief The automation view's param selection, through the menu glue's (`shell_host/automation_facts.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::AutomationSelection& automation_selection();

/// @brief The automation view's arrangement frame, through the arranger's frame routine, and the auditioned track's
///        screen (`shell_host/automation_facts.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::AutomationArrangement& automation_arrangement();

} // namespace deluge::gui::shell_host
