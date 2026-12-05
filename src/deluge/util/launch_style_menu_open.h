#pragma once

/// @file
/// @brief "Is the clip-mode menu up?", asked by the undo log: its launch-style change is a step, though the menu is a
///        context menu over the view.
///
/// The header includes nothing for `util/note_editor_open.h`'s reason: `model/action/action_logger.cpp` is inside the
/// `model-includes-ui` rule's glob (`scripts/layers.toml`). The definition is beside the song menus' opener, in
/// `gui/ui/shell_host/song_menus.cpp`.

namespace deluge::gui::ui {

/// @return Whether the clip-mode menu (the LaunchStyle context menu, inside CLIP SETTINGS) is up.
bool launchStyleMenuOpen();

} // namespace deluge::gui::ui
