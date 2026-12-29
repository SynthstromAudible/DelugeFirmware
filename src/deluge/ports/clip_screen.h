#pragma once

/// @file
/// @brief The host's `ClipScreen`: the bodies of an instrument clip screen's arms, which the clip scenes call, and the
///        mod knob whose MIDI CC the select encoder changes.

import std.compat;

namespace deluge::ui::scenes::bind {
class ClipScreen;
} // namespace deluge::ui::scenes::bind

namespace deluge::ports {

/// @brief A clip screen's arm bodies (`deluge/ports/clip_screen.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::ClipScreen& clip_screen();

/// @brief The instrument clip root's main pad rows @p main_rows and sidebar rows @p side_rows (a bit each) asked to
///        draw again at once, as `main` asks; nothing while the root is not open (`deluge/ports/clip_screen.cpp`).
void redraw_clip_grid(uint32_t main_rows = 0xFFFFFFFF, uint32_t side_rows = 0xFFFFFFFF);

/// @brief The mod knob whose MIDI CC the select encoder changes while a MIDI clip's CC is being chosen.
/// @param knob A physical mod knob, or `kNumPhysicalModKnobs` and above for none.
void set_midi_cc_knob(uint8_t knob);
/// @return The mod knob `set_midi_cc_knob` last named.
[[nodiscard]] uint8_t midi_cc_knob();

} // namespace deluge::ports
