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
#include "ui/scenes/menu/nodes/detail.h"
#include "ui/scenes/menu/walk.h"

#include <algorithm>
#include <span>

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

deluge::ui::views::oled::MenuColumns present_columns(const MenuContext& ctx, const MenuState& st, const Node& page,
                                                     std::span<ColumnSlot> slots, MenuText& text) {
	const Node* kids[kMaxMenuColumns];
	const size_t n = build_column_list(ctx, page, std::span<const Node*>{kids, kMaxMenuColumns},
	                                   std::span<deluge::ui::widgets::oled::Column>{text.columns, kMaxMenuColumns},
	                                   std::span<NodeText>{text.column_labels, kMaxMenuColumns});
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
	// A member page drawn whole (`Node::page_draw`): legacy's `renderMenuItems` overrides, which number the focused
	// item among the member's own.
	text.page_call = {};
	if (n > 0) {
		const int32_t focus = detail::clamp_to(st.columns[st.depth].focused, 0, static_cast<int32_t>(n) - 1);
		const Node* member = bindings::group_member_of(page, ctx, static_cast<size_t>(focus));
		if (member != nullptr && member->page_draw != nullptr) {
			int32_t first = focus;
			while (first > 0 && bindings::group_member_of(page, ctx, static_cast<size_t>(first - 1)) == member) {
				first--;
			}
			text.page_call = {.member = member, .ctx = &ctx, .focus = focus - first};
		}
		if (text.page_call.member != nullptr && text.page_call.focus < text.page_call.member->page_draw_columns) {
			m.page = {.draw =
			              [](deluge::ui::widgets::oled::OledFrame& frame, int32_t, void* call) {
				              const auto& c = *static_cast<const MenuText::PageDrawCall*>(call);
				              c.member->page_draw(frame, *c.ctx, c.focus);
			              },
			          .ctx = &text.page_call};
		}
	}
	return m;
}

deluge::ui::views::oled::MenuSyncLevel present_sync_level(const MenuContext& ctx, const MenuState& st, const Node& node,
                                                          MenuText& text) {
	return {.title = display_text(node, ValueTextUse::Title, ctx, text.title),
	        .name = sync_level_name(node, ctx, st.edit_int, text.value)};
}

} // namespace deluge::ui::scenes::menu
