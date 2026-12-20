#pragma once

/// @file
/// @brief The menu entry's decisions as pure functions: what a main pad offered to the menu's shortcuts does
///        (`menuShortcutPadAction`), and the SHIFT overview's colours (`clipShortcutsOverviewColours`).

#include "ui/scenes/menu/context.h"

import std;
import deluge.ui.gfx.color;

namespace deluge::ui::scenes::services {

/// @brief Which shortcut mode the press is in, as the host's UI mode says (`ShortcutPadGate`, value for value).
enum class ShortcutGate : uint8_t {
	Forward,  ///< not a shortcut press: the view keeps it
	Swallow,  ///< outside the two shortcut modes: taken, and nothing happens
	Shift,    ///< SHIFT held
	Audition, ///< an audition held over the instrument clip view
};

/// @brief What the press does.
enum class ShortcutPress : uint8_t {
	NotTaken,                     ///< the view keeps it
	Swallowed,                    ///< taken, nothing happens
	ComingSoon,                   ///< the "coming soon" popup
	NoteRowEditorOnPlayDirection, ///< audition + play direction: the note-row editor on PLAY DIRECTION
	OpenAtShortcut,               ///< the menu opens (or re-roots) where the pad's shortcut lands
};

/// @brief What the host knows about the press.
struct ShortcutPressFacts {
	bool on = false;
	uint8_t x = 0;
	uint8_t y = 0;
	bool shift = false;
	bool root_keeps_pad = false; ///< SHIFT + this pad is the root's own (the automation view's toggles)
	ShortcutGate gate = ShortcutGate::Forward;
	bool has_clip = false;
	bool editing_nothing = false;      ///< a kit with neither affect-entire nor a selected row
	bool coming_soon = false;          ///< the pad's shortcut is one main says is coming
	bool has_pad_node = false;         ///< the pad has a shortcut node
	bool menu_over_automation = false; ///< the menu is current over the automation view
	bool pad_is_automation_item = false;
	bool pad_is_sequence_direction = false;
	bool instrument_clip = false;
	bool horizontal_menus = false;     ///< the horizontal-menus feature setting is on
	bool instrument_clip_root = false; ///< the root view is the instrument clip view
	int32_t auditioned_rows = 0;       ///< the clip view's audition pads held
};

/// @brief `menuShortcutPadAction`'s decision for the press @p f.
[[nodiscard]] ShortcutPress shortcut_press(const ShortcutPressFacts& f);

/// @brief The overview's colours, [y][x].
using ShortcutOverview = std::array<std::array<gfx::Color, 16>, 8>;

/// @brief Each main pad the colour of the shortcut it opens under @p ctx; black when the editor edits nothing.
/// @param kit_global_fx_latch Whether the menu edits the kit's own effects (the latch), which picks what is asked:
///                            the clip's affect-entire picks the table, as main's items ask `editingKitAffectEntire()`.
[[nodiscard]] ShortcutOverview shortcut_overview(const menu::MenuContext& ctx, bool kit_global_fx_latch);

} // namespace deluge::ui::scenes::services
