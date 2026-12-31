#pragma once

/// @file
/// @brief A real menu up over the root view, as a menu or a browser is while it is up: the guest open on the song's
///        settings, the one UI the stack holds over a root.

#include "util/menu_entry.h"

namespace deluge::ui::scenes::spec {

/// @brief Open the song's settings menu over the root, as SHIFT + SELECT does on the session view.
/// @return Whether the guest opened.
inline bool open_menu_over_root() {
	return deluge::gui::ui::openMenu(/*clip=*/nullptr, /*sourceIndex=*/0, /*performanceView=*/false,
	                                 /*sessionOrArrangerRoot=*/true, /*sessionViewRoot=*/true, /*kitGlobalFx=*/false);
}

} // namespace deluge::ui::scenes::spec
