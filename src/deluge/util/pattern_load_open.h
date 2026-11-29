#pragma once

/// @file
/// @brief "Is the pattern load browser up?", asked by the undo log (the browser's pastes and previews are actions on
///        the clip's notes) and the timeline's zoom (no pin animation under the browser).
///
/// The header includes nothing for `util/note_editor_open.h`'s reason: `model/action/action_logger.cpp` is inside the
/// `model-includes-ui` rule's glob (`scripts/layers.toml`). The definition is beside the browser's opener, in
/// `gui/ui/shell_host/load_browsers.cpp`.

namespace deluge::gui::ui {

/// @return Whether the pattern load browser scene is up.
bool patternLoadOpen();

} // namespace deluge::gui::ui
