#pragma once

/// @file
/// @brief What a menu opens over, as the view shows it, from the clip a legacy view has open.

#include "ui/scenes/menu/context.h"
#include "ui/scenes/services/view_state.h"

class Clip;

namespace deluge::gui {

/// @brief @p clip as the menu's view: its address and track, what plays it, the kit row selected (and whether its note
///        row is in the clip), and the clip's affect-entire.
/// @param clip The clip the menu opens over, or null for a song-level or settings menu.
[[nodiscard]] deluge::ui::scenes::services::MenuView menuViewOf(::Clip* clip);

/// @brief The greyout arm the root UI on screen gives a menu over it -- `SoundEditor::getGreyoutColsAndRows`' switch on
///        `getRootUI()->getUIType()` (`origin/main:src/deluge/gui/ui/sound_editor.cpp`), which `src/ui/scenes` may not
///        ask.
[[nodiscard]] deluge::ui::scenes::menu::MenuContext::RootGreyout menuRootGreyout();

/// @return The root view under a menu opened now, as the menu's context names it.
[[nodiscard]] deluge::ui::scenes::menu::RootView menuRootView();

} // namespace deluge::gui
