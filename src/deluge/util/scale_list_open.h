#pragma once

/// @file
/// @brief "Is SHIFT + SCALE's scale list up?", asked by the undo log: the list's change of scale is a step, though the
///        list is a menu over the view.
///
/// The header includes nothing for `util/note_editor_open.h`'s reason: `model/action/action_logger.cpp` is inside the
/// `model-includes-ui` rule's glob (`scripts/layers.toml`). The definition is beside the song menus' opener, in
/// `gui/ui/shell_host/song_menus.cpp`.

namespace deluge::gui::ui {

/// @return Whether the scale list (the SelectScale context menu) is up.
bool scaleListOpen();

} // namespace deluge::gui::ui
