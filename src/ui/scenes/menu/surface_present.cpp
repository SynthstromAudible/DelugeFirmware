/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

/// @file
/// @brief The menu's present step. See `ui/scenes/menu/surface_present.h`.

#include "ui/scenes/menu/surface_present.h"

#include "ui/scenes/menu/bindings.h"
#include "ui/scenes/menu/menu_core.h"
#include "ui/scenes/menu/menu_state.h"
#include "ui/scenes/menu/node.h"
#include "ui/scenes/menu/nodes/detail.h"
#include "ui/scenes/menu/present.h"
#include "ui/scenes/menu/walk.h"
#include "ui/views/grid/blink.h"
#include "ui/views/oled/menu.h"
#include "ui/widgets/core/frame_context.h"
#include "ui/widgets/grid/shortcut_blink.h"
#include "ui/widgets/oled/columns.h"
#include "ui/widgets/oled/list.h"
#include "ui/widgets/oled/value_steps.h"
#include "ui/widgets/oled/values.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace deluge::ui::scenes::menu {

namespace {

/// @p fn's `ValueTextUse::Column` text for @p value in @p out, or empty when it falls back to the digits.
std::string_view column_text(ValueTextFn fn, const MenuContext& ctx, int32_t value, std::span<char> out) {
	if (fn == nullptr) {
		return {};
	}
	const ValueText vt = fn(ctx, value, ValueTextUse::Column, out);
	return vt.fallback ? std::string_view{} : std::string_view{out.data(), std::min(vt.length, out.size())};
}

/// The editors' own label buffer was 24 characters: the same bound, so a long label cuts where it always has.
std::span<char> label_span(MenuText& text) {
	return std::span<char>{text.value}.first(24);
}

} // namespace

deluge::ui::widgets::core::InputClaims owned_input(const MenuContext& ctx, const MenuState& st) {
	deluge::ui::widgets::core::InputClaims c{};
	c.back = st.depth > 0; // `render_oled` reads Back only below the root
	const Node* node = focused(st);
	if (node == nullptr) {
		return c;
	}
	switch (node->kind) {
	case Kind::Submenu:
		if (is_horizontal(ctx, *node)) {
			// `MenuScene::apply_column_turn` reads the turn on every page; the press goes to `columns` on a relevant
			// submenu column and to the value column's own read otherwise, which leaves an irrelevant submenu column's.
			c.turn = true;
			const Node* kids[kMaxMenuColumns];
			const size_t n = visible_children(ctx, *node, std::span<const Node*>{kids, kMaxMenuColumns});
			if (n > 0) {
				const Node& kid = *kids[detail::clamp_to(st.columns[st.depth].focused, 0, static_cast<int32_t>(n) - 1)];
				c.select = kid.kind != Kind::Submenu || bindings::relevant(kid, ctx);
			}
		}
		else {
			c.turn = c.select = true; // `list`
		}
		break;
	case Kind::Decimal:
		// A `DecimalWithoutScrolling` draws as an integer screen; `show_decimal` moves its cursor with the scroll.
		c.horizontal = node->bind.leaf_text == nullptr;
		c.turn = c.select = true;
		break;
	case Kind::Range:
		// `present_range` presents only the title for a range without a spec.
		if (node->bind.range_spec != nullptr && node->bind.range_spec->format != nullptr) {
			c.turn = c.select = c.horizontal = true;
		}
		break;
	case Kind::Int:
	case Kind::Enum:
	case Kind::Toggle:
	case Kind::SyncLevel:
		c.turn = c.select = true;
		break;
	case Kind::Custom:
		if (node->custom != nullptr) {
			const deluge::ui::widgets::core::InputClaims item = node->custom->owned_input(ctx, st);
			c.turn = item.turn;
			c.edit0 = item.edit0;
			c.edit1 = item.edit1;
			c.horizontal = item.horizontal;
			c.vertical = item.vertical;
			c.select = item.select;
			// An item may take BACK for itself (the range picker cancelling an edge), at the root as below it.
			c.back = c.back || item.back;
		}
		break;
	default:
		break;
	}
	return c;
}

deluge::ui::views::oled::MenuList present_list(const MenuContext& ctx, const Node& node, MenuText& text) {
	const Node* kids[kMaxMenuChildren];
	const size_t n = visible_children(ctx, node, kids);
	bool noted = false;
	for (size_t i = 0; i < n; i++) {
		deluge::ui::widgets::oled::ListRow& row = text.rows[i];
		row = {};
		row.label = display_text(*kids[i], ValueTextUse::Name, ctx, text.labels[i]);
		row.icon = row_icon(*kids[i], ctx);
		row.selectable = true;
		if (!noted) {
			row.below = row_note(*kids[i], ctx, text.note);
			noted = !row.below.empty();
		}
	}
	return {.title = display_text(node, ValueTextUse::Title, ctx, text.title),
	        .rows = std::span<const deluge::ui::widgets::oled::ListRow>{text.rows, n}};
}

deluge::ui::views::oled::MenuInt present_int(const MenuContext& ctx, const MenuState& st, const Node& node,
                                             MenuText& text) {
	deluge::ui::views::oled::MenuInt m{.title = display_text(node, ValueTextUse::Title, ctx, text.title),
	                                   .value = st.edit_int,
	                                   .range = bindings::range(node, ctx)};
	// A param is legacy's `IntegerContinuous` (`patched_param::Integer`, `UnpatchedParam`): the digits over a value
	// bar.
	m.look = {.unit = node.bind.style.unit,
	          .off_at_zero = node.bind.style.off_at_zero,
	          .continuous = node.bind.param.valid(),
	          .label_in_digits = node.bind.style.label_in_digits,
	          .label = column_text(node.bind.leaf_text, ctx, st.edit_int, label_span(text))};
	if (node.bind.leaf_lines != nullptr) {
		m.has_lines = true;
		m.lines = node.bind.leaf_lines(ctx, st.edit_int, text.value);
	}
	return m;
}

deluge::ui::views::oled::MenuDecimal present_decimal(const MenuContext& ctx, const MenuState& st, const Node& node,
                                                     deluge::ui::widgets::oled::DecimalTick tick, MenuText& text) {
	return {.title = display_text(node, ValueTextUse::Title, ctx, text.title),
	        .value = st.edit_int,
	        .places = node.bind.decimal_places,
	        .edit_pos = st.decimal_pos,
	        .tick = tick,
	        .word = column_text(node.bind.decimal_word, ctx, st.edit_int, label_span(text))};
}

deluge::ui::views::oled::MenuEnum present_enum(const MenuContext& ctx, const MenuState& st, const Node& node,
                                               MenuText& text) {
	const size_t n = bindings::names(node, ctx, text.names, text.name_digits);
	return {.title = display_text(node, ValueTextUse::Title, ctx, text.title),
	        .index = st.enum_index,
	        .names = std::span<const std::string_view>{text.names, n}};
}

deluge::ui::views::oled::MenuToggle present_toggle(const MenuContext& ctx, const MenuState& st, const Node& node,
                                                   MenuText& text) {
	return {.title = display_text(node, ValueTextUse::Title, ctx, text.title),
	        .value = st.edit_bool,
	        .off = detail::text_of(nodes::kToggleWords[0], text.toggle_words[0]),
	        .on = detail::text_of(nodes::kToggleWords[1], text.toggle_words[1])};
}

deluge::ui::views::oled::MenuRange present_range(const MenuContext& ctx, const MenuState& st, const Node& node,
                                                 MenuText& text) {
	deluge::ui::views::oled::MenuRange m{.title = display_text(node, ValueTextUse::Title, ctx, text.title)};
	const RangeSpec* spec = node.bind.range_spec;
	if (spec == nullptr || spec->format == nullptr) {
		// `validate_tree` reports this (`Issue::Kind::RangeWithoutSpec`); the title alone is the fail-visible choice.
		return m;
	}
	m.has_ends = true;
	m.edge = st.edit_edge;
	// `getText(buffer, &leftLength, &rightLength, editingRangeEdge == RangeEdit::OFF)`; the spelling reads its setting
	// through the context.
	m.lower = spec->format(st.edit_int, &ctx, text.lower);
	const bool show_just_one =
	    st.edit_edge == deluge::ui::widgets::oled::RangeEdge::Off && st.edit_int == st.edit_upper;
	m.upper = show_just_one ? std::string_view{} : spec->format(st.edit_upper, &ctx, text.upper);
	return m;
}

std::span<const Node* const> list_columns(const MenuContext& ctx, const Node& page, MenuText& text) {
	text.column_count = build_column_list(ctx, page, std::span<const Node*>{text.column_nodes, kMaxMenuColumns},
	                                      std::span<deluge::ui::widgets::oled::Column>{text.columns, kMaxMenuColumns},
	                                      std::span<NodeText>{text.column_labels, kMaxMenuColumns});
	return {text.column_nodes, text.column_count};
}

deluge::ui::views::oled::MenuColumns present_columns(const MenuContext& ctx, const MenuState& st, const Node& page,
                                                     std::span<ColumnSlot> slots, MenuText& text) {
	const Node* const* kids = text.column_nodes;
	const size_t n = text.column_count;
	for (size_t i = 0; i < n; i++) {
		const Node& kid = *kids[i];
		// A `Binding::adjust` node stages no absolute value -- only `bindings::read` is ever meaningful for it, so its
		// column always re-reads rather than consulting `st.tick.value_node`/`edit_int`. That leaves one frame of lag
		// before the commit's write is visible here, because renders never write the model; `node.h`'s `AdjustFn` doc
		// names this rather than working around it.
		const bool has_staged_edit = kid.bind.adjust == nullptr && st.tick.value_node == &kid;
		int32_t value = bindings::read(kid, ctx);
		if (has_staged_edit) {
			value = kid.kind == Kind::Enum     ? st.enum_index
			        : kid.kind == Kind::Toggle ? int32_t{st.edit_bool}
			                                   : st.edit_int;
		}
		present_column(kid, ctx, value, slots[i], text.columns[i]);
	}

	deluge::ui::views::oled::MenuColumns m{.title = page_title(ctx, st, text.title),
	                                       .cols = std::span<const deluge::ui::widgets::oled::Column>{text.columns, n}};
	// A member page drawn whole (`Node::page_present`): legacy's `renderMenuItems` overrides, which number the focused
	// item among the member's own.
	if (n > 0) {
		const int32_t focus = detail::clamp_to(st.columns[st.depth].focused, 0, static_cast<int32_t>(n) - 1);
		const Node* member = bindings::group_member_of(page, ctx, static_cast<size_t>(focus));
		if (member != nullptr && member->page_present != nullptr) {
			int32_t first = focus;
			while (first > 0 && bindings::group_member_of(page, ctx, static_cast<size_t>(first - 1)) == member) {
				first--;
			}
			if (focus - first < member->page_draw_columns) {
				m.page = member->page_present(ctx, focus - first);
			}
		}
	}
	return m;
}

deluge::ui::views::grid::BlinkPads present_blinks(const MenuState& st, uint32_t now_ms) {
	const uint32_t step = deluge::ui::widgets::grid::blink_step(st.blink_anchor_ms, now_ms);
	return {.plan = st.blink_plan, .step = step, .fire = step != st.blink_fired_step};
}

deluge::ui::views::oled::MenuSyncLevel present_sync_level(const MenuContext& ctx, const MenuState& st, const Node& node,
                                                          MenuText& text) {
	return {.title = display_text(node, ValueTextUse::Title, ctx, text.title),
	        .name = sync_level_name(node, ctx, st.edit_int, text.value)};
}

} // namespace deluge::ui::scenes::menu
