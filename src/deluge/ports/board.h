#pragma once

/// @file
/// @brief What the ports read of the board, from the shell's input lowering: the buttons and pads held, SHIFT, and a
///        press used up so its release does nothing.
///
/// The app installs its shell's lowering at construction. Until then, and with none installed, nothing is held.

#include "ui/shell/profile.h"

import std.compat;

namespace deluge::ui::shell {
class InputLowering;
}

namespace deluge::ports::board {

/// @brief The lowering the reads answer from; null for none.
void install(deluge::ui::shell::InputLowering* lowering);

/// @return The lowering installed; null for none.
[[nodiscard]] deluge::ui::shell::InputLowering* lowering();

/// @return Whether @p button is held.
[[nodiscard]] bool held(deluge::ui::shell::ButtonId button);

/// @return Whether SHIFT is held or stuck on.
[[nodiscard]] bool shift();

/// @return Whether the pad at @p x, @p y (sidebar columns included) is held.
[[nodiscard]] bool pad_held(uint8_t x, uint8_t y);

/// @brief RECORD's press is spent on what it did while held: its release neither arms nor disarms recording.
void spend_record_press();

/// @brief SHIFT unstuck: the sticky setting went off.
void clear_shift_sticky();

/// @brief The pads held forgotten: their releases may never come (a song swap's end of held presses).
void forget_held_pads();

} // namespace deluge::ports::board
