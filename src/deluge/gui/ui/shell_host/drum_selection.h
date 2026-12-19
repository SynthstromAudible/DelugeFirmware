#pragma once

/// @file
/// @brief Selecting a kit's drum, and what shows the selection: one body for the clip grid's auditions and edits and
///        for the rows a kit's MIDI input selects, which the kit posts and the UI applies at its notify drain.

#include "ui/scenes/bind/ports/audition_voices.h"

class Drum;
class Kit;

namespace deluge::gui::shell_host {

/// @brief Selects @p drum in @p kit (the current clip's kit when null) and refreshes what shows it: the knobs' owner
///        unless AFFECT ENTIRE is on, the automation overview, the sidebar. Changes no selection while a menu other
///        than the note editors is open, or while the selection is frozen; still refreshes then.
/// @param drum               The drum, or nullptr for none.
/// @param redraw             Whether to refresh what shows the selection.
/// @param kit                The drum's kit; null for the current clip's.
/// @param send_midi_feedback Whether a changed knobs' owner sends MIDI follow feedback.
void select_drum(Drum* drum, bool redraw = true, Kit* kit = nullptr, bool send_midi_feedback = true);

/// @brief @p drum named as the clip screens name a selected drum ("NONE" for none, the new-row choice's), a MIDI or
///        gate drum flashing its LED: for the legacy clip root's callers.
void show_drum_name(Drum* drum);

/// @return @p drum as an audition or the drum creator names it.
[[nodiscard]] deluge::ui::scenes::bind::DrumShown drum_shown(Drum& drum);

/// @brief Applies the row each of the song's kits' MIDI input posted (`Kit::take_midi_selection`).
void apply_midi_drum_selections();

} // namespace deluge::gui::shell_host
