#pragma once

/// @file
/// @brief The record-threshold readout: a popup of the song's threshold mode that stays until RECORD's release takes it
///        down, and that a turn of the select encoder edits while it is up.

import std.compat;

class Song;

namespace deluge::gui::ui::threshold_readout {

/// @brief A select-encoder turn while RECORD is held: edit the song's mode when the readout is up, then show it.
/// @param song   The song whose threshold mode it is.
/// @param offset The turn's detents, saturated.
void turn(Song& song, int8_t offset);

/// @return Whether the readout is still up: nothing has timed it out, cancelled it or taken the popup slot.
[[nodiscard]] bool up();

} // namespace deluge::gui::ui::threshold_readout
