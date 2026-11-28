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
/// @brief The menu's OLED rendering. See `ui/scenes/menu/view.h`.

#include "ui/scenes/menu/view.h"

#include "ui/scenes/menu/walk.h"

#include "ui/scenes/menu/bindings.h"
#include "ui/scenes/menu/nodes/detail.h"

#include "ui/widgets/oled/list.h"
#include "ui/widgets/oled/text.h"

#include "gui/l10n/strings.h"
#include "ui/widgets/core/metrics.h"
#include "ui/widgets/oled/columns.h"
#include "ui/widgets/oled/values.h"

#include <algorithm>
#include <span>

namespace deluge::ui::scenes::menu {

using deluge::ui::shell::SurfaceRole;
using deluge::ui::shell::TextScratch;
using namespace detail;

void MenuView::render(MenuCore core, deluge::ui::widgets::oled::OledFrame& f, const Node& node_ref) {
	MenuContext& ctx = core.ctx;
	MenuState& st = core.st;
	const Node* node = &node_ref;
	switch (node->kind) {
	case Kind::Custom:
		if (node->custom != nullptr) {
			st.tick.render_resp = node->custom->draw(f, ctx, st);
		}
		break;
	default: {
		// Every `Kind` `node.h` declares has an arm here or in `MenuScene::draw_screen`. Nothing in the current tree
		// reaches this arm; it stays only so a newly added `Kind` still draws its title rather than nothing at all
		// until its own interpreter exists.
		NodeText scratch;
		deluge::ui::widgets::oled::title(f, display_text(*node, ValueTextUse::Title, ctx, scratch));
		break;
	}
	}
}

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
			// `render_horizontal` reads the turn on every page; the press goes to `columns` on a relevant submenu
			// column and to the value column's own read otherwise, which leaves an irrelevant submenu column's.
			c.turn = true;
			const Node* kids[kMaxMenuColumns];
			const size_t n = visible_children(ctx, *node, std::span<const Node*>{kids, kMaxMenuColumns});
			if (n > 0) {
				const Node& kid = *kids[clamp_to(st.columns[st.depth].focused, 0, static_cast<int32_t>(n) - 1)];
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
		// `render_leaf_range` draws only the title for a range without a spec.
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

} // namespace deluge::ui::scenes::menu
