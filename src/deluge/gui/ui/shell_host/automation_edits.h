#pragma once

/// @file
/// @brief The host's `AutomationEdits`: the automation editor's lane edits over the current song, as Edits, and the
///        editor's own clipboard.
///
/// A lane is written by its address exactly (`SetParamValue::Resolve::EXACT`, never the take the arrangement records
/// into), a cable its sound does not hold yet made first, in the write's own undo step. A knob position (the display
/// position less 64; not fixed point) becomes the lane's stored word (Q31, Q30 for a cable's depth) here, through the
/// param's knob mapping. The region writes join the open note-edit step, so a gesture's writes undo together; a paste,
/// a clear and a clear of every lane each open their own. The two-pad line keys its values through the FPU
/// (`float`), and the view's columns divide only there.

#include <cstdint>

namespace deluge::ui::scenes::bind {
class AutomationEdits;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief The automation editor's lane edits, and its own clipboard (`shell_host/automation_edits.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::AutomationEdits& automation_edits();

/// @brief The automation editor's clipboard emptied, as at boot.
void forget_automation_clipboard();

} // namespace deluge::gui::shell_host
