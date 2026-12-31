#pragma once

#include "base/notify/outcome.h"
#include "definitions_cxx.hpp"
#include "model/session/output_swaps.h"
#include "storage/load/randomize_drums.h"

namespace deluge::ports {

/// @brief Install the synchronous handler of the engines' outcomes: the steps that must happen at once (a UI mode, a
///        legacy view's repaint, knob focus, LEDs) run here, on the raising tier, before the queued presenters see
///        the same outcome. Called once by the composition root.
void installEngineHost();

/// @return The UI as an output swap asks for it now: idle under no UI mode, or a clip pressed in the song view.
[[nodiscard]] model::output_swaps::SwapContext swap_context();

/// @return The randomizer's gesture on the current kit clip, as it is pressed: AFFECT ENTIRE, the held auditions
///         and the kit's selected drum.
[[nodiscard]] storage::load::RandomizeRequest randomize_request();

/// @brief The randomizer's gesture (LOAD + the randomize pad) on the current kit clip: the walk started over its rows,
///        its gate closed until it ends, when any row it would take can be randomized.
/// @return DEALT_WITH when the walk started; NOT_DEALT_WITH when no row could be randomized, so the press is an
///         ordinary edit pad press.
ActionResult randomize_drum_samples();

/// @return Whether the root view shows a clip's audition pads, which a load redraws and the browser leaves the clip's.
[[nodiscard]] bool root_shows_audition_pads();

/// @brief The handler itself, for specs that drive it directly.
void handleOutcome(const base::notify::Outcome& outcome);

/// @return Whether a load holds the UI: a song's, an instrument's, a folder's import, a sample's claim or the drums'
///        randomizing, from its gate's closing until its opening (a song's from its release to its swap's end).
[[nodiscard]] bool load_gate_closed();

/// @return Whether a load's gate holds the UI back: closed, and no song's swap armed under it.
[[nodiscard]] bool load_gate_holds_ui();

} // namespace deluge::ports
