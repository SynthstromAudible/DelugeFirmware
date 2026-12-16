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
#include "ui/shell/profile.h"
#include "ui/views/grid/blink.h"
#include "ui/views/oled/menu.h"
#include "ui/widgets/core/frame_context.h"
#include "ui/widgets/oled/columns.h"
#include "ui/widgets/oled/list.h"
#include "ui/widgets/oled/values.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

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
	/// An enumeration's option names, and the digit storage behind any that fall back to digits.
	std::string_view names[kMaxDynamicNames];
	deluge::ui::shell::TextScratch name_digits[kMaxDynamicNames];
	/// A toggle's two words.
	deluge::ui::shell::TextScratch toggle_words[2];
	/// A horizontal page's columns, their nodes and their labels (`list_columns`).
	deluge::ui::widgets::oled::Column columns[kMaxMenuColumns]{};
	const Node* column_nodes[kMaxMenuColumns]{};
	NodeText column_labels[kMaxMenuColumns];
	size_t column_count = 0;
	/// A range's two ends.
	std::array<char, deluge::ui::widgets::oled::kRangeTextMax> lower{};
	std::array<char, deluge::ui::widgets::oled::kRangeTextMax> upper{};
};

/// @brief The inputs the focused screen claims, answered before it draws: the value turn (and a decimal's or range's
///        horizontal tick) `MenuScene::draw_screen` reads, the press and cursor its view's widgets read, Back below the
///        root, and a custom item's own (`CustomItem::owned_input`). `MenuScene::owns` reads it; it must match the
///        claims the draw makes, which the shell audits.
deluge::ui::widgets::core::InputClaims owned_input(const MenuContext& ctx, const MenuState& st);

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

/// @brief An `Enum` leaf's page for the staged `enum_index`, with every option's name.
deluge::ui::views::oled::MenuEnum present_enum(const MenuContext& ctx, const MenuState& st, const Node& node,
                                               MenuText& text);

/// @brief A `Toggle` leaf's page for the staged `edit_bool`, with main's DISABLED and ENABLED.
deluge::ui::views::oled::MenuToggle present_toggle(const MenuContext& ctx, const MenuState& st, const Node& node,
                                                   MenuText& text);

/// @brief A `Range` leaf's screen for the staged `edit_int`/`edit_upper` and `edit_edge`: both ends spelled by
///        `RangeSpec::format` (`Range::getText`), the upper left empty when the ends are equal and no edge is
///        selected. A range with no spelling presents its title alone.
deluge::ui::views::oled::MenuRange present_range(const MenuContext& ctx, const MenuState& st, const Node& node,
                                                 MenuText& text);

/// @brief List @p page's columns into @p text as `build_column_list` does, once per frame: the scene stages the turn on
///        the listed columns, then `present_columns` presents the same list.
/// @return The columns' nodes.
std::span<const Node* const> list_columns(const MenuContext& ctx, const Node& page, MenuText& text);

/// @brief A horizontal page: the columns `list_columns` put in @p text, each presented over its staged value where
///        this tick staged one (`present_column`), the page's title, and a member page drawn whole.
/// @param slots The columns' drawing storage, one per column; it outlives the view call.
deluge::ui::views::oled::MenuColumns present_columns(const MenuContext& ctx, const MenuState& st, const Node& page,
                                                     std::span<ColumnSlot> slots, MenuText& text);

/// @brief The shortcut blink's pads on this pass: the plan the scene settled (`MenuState::blink_plan`), the counter
/// step
///        @p now_ms falls in from the blink's anchor, and whether that step has not flashed yet.
deluge::ui::views::grid::BlinkPads present_blinks(const MenuState& st, uint32_t now_ms);

/// @brief A `SyncLevel` leaf's screen for the staged `edit_int`: OFF at zero, else its note length.
deluge::ui::views::oled::MenuSyncLevel present_sync_level(const MenuContext& ctx, const MenuState& st, const Node& node,
                                                          MenuText& text);

} // namespace deluge::ui::scenes::menu
