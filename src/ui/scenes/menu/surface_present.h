#pragma once

/// @file
/// @brief The menu's present step: for the focused page, the plain struct its OLED view draws
///        (`ui/views/oled/menu.h`), read from the context and the staged value and never written back.
///
/// Free functions over the context and state, both `const`, given no frame. The words they produce go into a
/// `MenuText` the scene owns, which outlives the view call; `ui/scenes/menu/present.h` stays the node-text and row-icon
/// unit these call.

#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/menu_state.h"
#include "ui/scenes/menu/node.h"
#include "ui/scenes/menu/present.h"
#include "ui/views/oled/menu.h"
#include "ui/widgets/oled/list.h"

#include <array>

namespace deluge::ui::scenes::menu {

/// @brief The words one menu screen points at: its title, a list's rows and their labels, a row's note, and a value's
///        label. One per scene, filled by the present step of the tick that draws it.
struct MenuText {
	NodeText title;
	NodeText labels[kMaxMenuChildren];
	/// One row's note per list: only `Linked` writes one, and its list holds it once.
	char note[sizeof(NodeText::chars)];
	deluge::ui::widgets::oled::ListRow rows[kMaxMenuChildren];
	/// A value's own label: a leaf's text, a decimal's word, a sync level's name, a follow channel's number.
	std::array<char, 32> value{};
};

/// @brief A vertical page: @p node's title and its visible children as rows, each with its icon and the first note.
deluge::ui::views::oled::MenuList present_list(const MenuContext& ctx, const Node& node, MenuText& text);

/// @brief An `Int` leaf's number screen for the staged `edit_int` (and a `Decimal` that names its value, which draws
///        as one): its look from `Binding::style`, a param drawn continuous, `leaf_text`'s label, `leaf_lines`' screen.
deluge::ui::views::oled::MenuInt present_int(const MenuContext& ctx, const MenuState& st, const Node& node,
                                             MenuText& text);

/// @brief A `Decimal` leaf's number screen for the staged `edit_int` and `decimal_pos`, with `decimal_word`'s word.
/// @param tick What this tick's input moved, for the cursor's blink.
deluge::ui::views::oled::MenuDecimal present_decimal(const MenuContext& ctx, const MenuState& st, const Node& node,
                                                     deluge::ui::widgets::oled::DecimalTick tick, MenuText& text);

/// @brief A `SyncLevel` leaf's screen for the staged `edit_int`: OFF at zero, else its note length.
deluge::ui::views::oled::MenuSyncLevel present_sync_level(const MenuContext& ctx, const MenuState& st, const Node& node,
                                                          MenuText& text);

} // namespace deluge::ui::scenes::menu
