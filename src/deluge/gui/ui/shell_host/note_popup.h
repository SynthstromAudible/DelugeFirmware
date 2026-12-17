#pragma once

/// @file
/// @brief The clip view's note popup, which `shell_host/note_edits.cpp` raises and owns: which popup it is and whether
///        it is still up.

#include "base/notify/notice_queue.h"

#include <cstdint>
#include <optional>

namespace deluge::gui::shell_host {

/// @brief The clip view's note popup: a held note's or audition's name, or a note turn's readout, the popup a later
///        detent and the auditions' end ask about. @p token is the one just raised; 0 leaves the last one standing.
void own_note_popup(deluge::base::notify::PopupToken token);

/// @brief Whether the clip view's note popup is still up: nothing else took the slot since it was raised.
[[nodiscard]] bool note_popup_up();

/// @brief The `PopupType` value of the clip view's note popup while it is up, else nothing.
[[nodiscard]] std::optional<uint8_t> note_popup_type();

} // namespace deluge::gui::shell_host
