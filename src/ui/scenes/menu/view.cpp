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
	case Kind::Submenu:
		render_horizontal(core, f, *node);
		break;
	case Kind::Enum:
		render_leaf_enum(core, f, *node);
		break;
	case Kind::Toggle:
		render_leaf_toggle(core, f, *node);
		break;
	case Kind::Range:
		render_leaf_range(core, f, *node);
		break;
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

int32_t MenuView::accelerated_detents(deluge::ui::widgets::oled::OledFrame& f, int8_t turned) {
	// `main`'s encoder task hands each turn over as the board decodes it, and `HorizontalMenu::selectEncoderAction`
	// accelerates each on the clock as it is handed over, truncating each product to an int. The tick holds the turns
	// that came since the last one: each is accelerated on the time the board decoded it, or on the tick's clock when
	// the host gave it none.
	const double tick_time = static_cast<double>(f.acceleration_clock_ms()) / 1000.0;
	const std::span<const deluge::ui::widgets::core::TimedTurn> turns = f.turns();
	if (turns.empty()) {
		return static_cast<int32_t>(turned
		                            * horizontal_acceleration_.advance(
		                                turned, tick_time, deluge::ui::widgets::core::kHorizontalMenuAcceleration));
	}
	int32_t detents = 0;
	for (const deluge::ui::widgets::core::TimedTurn& turn : turns) {
		const double time = turn.time_us != 0 ? static_cast<double>(turn.time_us) / 1'000'000.0 : tick_time;
		detents +=
		    static_cast<int32_t>(turn.detents
		                         * horizontal_acceleration_.advance(
		                             turn.detents, time, deluge::ui::widgets::core::kHorizontalMenuAcceleration));
	}
	return detents;
}

void MenuView::render_horizontal(MenuCore core, deluge::ui::widgets::oled::OledFrame& f, const Node& node) {
	MenuContext& ctx = core.ctx;
	MenuState& st = core.st;
	const Node* kids[kMaxMenuColumns];
	deluge::ui::widgets::oled::Column cols[kMaxMenuColumns]{};
	NodeText label_scratch[kMaxMenuColumns];
	const size_t n = build_column_list(ctx, node, std::span<const Node*>{kids, kMaxMenuColumns},
	                                   std::span<deluge::ui::widgets::oled::Column>{cols, kMaxMenuColumns},
	                                   std::span<NodeText>{label_scratch, kMaxMenuColumns});

	// `HorizontalMenu::selectEncoderAction` (`origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`): the select
	// turn edits the focused column and never moves focus. A horizontal menu is itself a submenu, so
	// `SoundEditor::selectEncoderAction` hands it the raw offset --
	// no SHIFT multiplier here -- and a submenu column is left alone (the `isSubmenu` early return). The edit is the
	// offset times `calcNextKnobSpeed` (`kHorizontalMenuAcceleration`), truncated
	// to an int as legacy's `int32_t` parameter does. The turn is read (and claimed) BEFORE `columns`
	// draws the page, so a detent edits the column the user was looking at; `columns` itself no
	// longer touches the turn at all (`ui/widgets/oled/columns.cpp`'s own note).
	const int32_t focus = n == 0 ? 0 : clamp_to(st.columns[st.depth].focused, 0, static_cast<int32_t>(n) - 1);
	const int8_t turned = f.turn();
	f.claim_turn();
	if (n != 0 && turned != 0 && kids[focus]->kind != Kind::Submenu) {
		const Node& target = *kids[focus];
		// `Binding::permitted`: legacy's `selectEncoderActionIsPermitted()` check, consulted *before* the edit and
		// *before* the notification (the refusal arm of `HorizontalMenu::selectEncoderAction` in
		// `origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`, ahead of its edit and `displayNotification`
		// calls). A refusal stages nothing and raises no notification here -- the hook raises its own popup, exactly as
		// legacy's side effect does.
		if (target.bind.permitted == nullptr || target.bind.permitted(ctx)) {
			int32_t detents = accelerated_detents(f, turned);
			if (target.bind.reverse_in_horizontal != nullptr && target.bind.reverse_in_horizontal(ctx)) {
				detents = -detents;
			}
			if (target.bind.adjust != nullptr) {
				// `Binding::adjust`: accumulate the turn's detents rather than
				// computing `moved` -- an offset write (`instrumentClipView.adjustVelocity` and
				// its siblings) has no absolute value to stage, so there is nothing to put in
				// `edit_int`/`enum_index` here. The column below reads `bindings::read` for this
				// node instead of any edit storage, for the same reason.
				st.tick.edit_offset += detents;
			}
			else {
				const IntRange range = bindings::range(target, ctx);
				// The toolkit's own guard: a zero `step` would give a dead select knob
				// (`coarse_step` in `ui/widgets/oled/value_steps.cpp`).
				int32_t step = range.step != 0 ? range.step : 1;
				// `getNumberEditSize` on a horizontal page (`origin/main:src/deluge/gui/menu_item/decimal.cpp`): a
				// Decimal moves 1.00 a detent, 0.01 with SELECT or SHIFT held; a node's own `HorizontalStep` overrides
				// either.
				const HorizontalStep& hs = target.bind.horizontal_step;
				if (target.kind == Kind::Decimal || hs.coarse != 0) {
					const int32_t coarse = hs.coarse != 0 ? hs.coarse : (target.kind == Kind::Decimal ? 100 : step);
					const int32_t fine = hs.fine != 0 ? hs.fine : 1;
					step = (f.select_held() || f.shift()) ? fine : coarse;
				}
				int32_t current = bindings::read(target, ctx);
				const std::optional<int32_t> turned_to =
				    target.bind.turn != nullptr ? target.bind.turn(ctx, current, detents) : std::nullopt;
				if (hs.restart_from_negative && detents > 0 && current < 0) {
					current = -step;
				}
				int32_t moved = current + detents * step;
				if (target.bind.wrap_in_horizontal && range.max >= range.min) {
					const int32_t span = range.max - range.min + 1;
					moved = range.min + (((moved - range.min) % span) + span) % span;
				}
				moved = clamp_to(turned_to.value_or(moved), range.min, range.max);
				// Set on every permitted turn, clamp or not: legacy calls `child->selectEncoderAction(...)` and
				// `displayNotification(child)` unconditionally once it has decided the turn is permitted
				// (`selectEncoderActionIsPermitted()` in `HorizontalMenu::selectEncoderAction`) -- it never re-reads
				// the value first to see whether the clamp actually moved it. Gating this on `moved != current` dropped
				// the notification on a turn already at an endpoint; `commit_value` writing the same value back at a
				// clamp is harmless, exactly as legacy's own re-write is.
				switch (target.kind) {
				case Kind::Enum:
					st.enum_index = moved;
					break;
				case Kind::Toggle:
					st.edit_bool = moved != 0;
					break;
				default:
					st.edit_int = moved;
					break;
				}
			}
			st.tick.value_changed = true;
			st.tick.value_node = &target;
		}
	}

	// Everything a `Column` points at has to outlive the `columns` call.
	std::span<ColumnSlot> slots{column_slots_};
	for (size_t i = 0; i < n; i++) {
		const Node& kid = *kids[i];
		// A `Binding::adjust` node stages no absolute value (see the edit block above) -- only
		// `bindings::read` is ever meaningful for it, so its column always re-reads rather than
		// consulting `st.tick.value_node`/`edit_int`. That leaves one frame of lag before the commit's
		// write is visible here, because renders never write the model; `node.h`'s `AdjustFn` doc
		// names this rather than working around it.
		const bool has_staged_edit = kid.bind.adjust == nullptr && st.tick.value_node == &kid;
		int32_t value = bindings::read(kid, ctx);
		if (has_staged_edit) {
			value = kid.kind == Kind::Enum     ? st.enum_index
			        : kid.kind == Kind::Toggle ? int32_t{st.edit_bool}
			                                   : st.edit_int;
		}
		present_column(kid, ctx, value, slots[i], cols[i]);
	}

	NodeText title_scratch;
	// `f.bounds()`, not `menu_rect(f)`: this widget owns the whole panel including its own title
	// band (`columns` in `ui/widgets/oled/columns.h`).
	// A member page drawn whole (`Node::page_draw`): legacy's `renderMenuItems` overrides, which number the focused
	// item among the member's own.
	struct PageDrawCall {
		const Node* member;
		const MenuContext* ctx;
		int32_t focus;
	};
	PageDrawCall call{};
	deluge::ui::widgets::oled::PageRender page_render{};
	if (n > 0) {
		const int32_t focus = clamp_to(st.columns[st.depth].focused, 0, static_cast<int32_t>(n) - 1);
		const Node* member = bindings::group_member_of(node, ctx, static_cast<size_t>(focus));
		if (member != nullptr && member->page_draw != nullptr) {
			int32_t first = focus;
			while (first > 0 && bindings::group_member_of(node, ctx, static_cast<size_t>(first - 1)) == member) {
				first--;
			}
			call = PageDrawCall{.member = member, .ctx = &ctx, .focus = focus - first};
		}
		if (call.member != nullptr && call.focus < call.member->page_draw_columns) {
			page_render = {.draw =
			                   [](deluge::ui::widgets::oled::OledFrame& frame, int32_t, void* ctx) {
				                   const auto& c = *static_cast<const PageDrawCall*>(ctx);
				                   c.member->page_draw(frame, *c.ctx, c.focus);
			                   },
			               .ctx = &call};
		}
	}
	st.tick.render_resp = deluge::ui::widgets::oled::columns(
	    f, f.bounds(), st.columns[st.depth], std::span<const deluge::ui::widgets::oled::Column>{cols, n},
	    page_title(ctx, st, title_scratch), page_render);

	// `columns` claims the press only for a submenu column (`columns` in `ui/widgets/oled/columns.cpp`), so a press on
	// a *value* column reaches nobody. `after_render` answers it as `Submenu::selectButtonPress` forwarding to the
	// focused item does (`Submenu::selectButtonPress` in `origin/main:src/deluge/gui/menu_item/submenu.cpp`): enter its
	// `select_chain` target, or `ascend()` -- see `MenuTick::column_press`'s own doc for why that is not
	// `HorizontalMenu::handleItemAction`. The read is on the same frame instance `columns` was handed, so the claim is
	// idempotent (`ui/widgets/core/frame_context.h`, rule 2) and never trips `double_claim`.
	const int32_t settled = n == 0 ? -1 : clamp_to(st.columns[st.depth].focused, 0, static_cast<int32_t>(n) - 1);
	if (settled >= 0 && kids[settled]->kind != Kind::Submenu) {
		st.tick.column_press = f.select_pressed();
	}
}

void MenuView::render_leaf_range(MenuCore core, deluge::ui::widgets::oled::OledFrame& f, const Node& node) {
	MenuContext& ctx = core.ctx;
	MenuState& st = core.st;
	NodeText scratch;
	deluge::ui::widgets::oled::title(f, display_text(node, ValueTextUse::Title, ctx, scratch));

	const RangeSpec* spec = node.bind.range_spec;
	if (spec == nullptr || spec->format == nullptr) {
		// `validate_tree` reports this (`Issue::Kind::RangeWithoutSpec`); drawing the title and
		// nothing else is the same fail-visible choice `render_oled`'s null-custom arm makes.
		return;
	}

	// `f.bounds()`, NOT `menu_rect(f)`, for `views::oled::menu_int`'s reason: `range_value` places its
	// digits at a rect-relative `kValueY` calibrated for the whole panel.
	const deluge::ui::widgets::core::Response r =
	    deluge::ui::widgets::oled::range_value(f, f.bounds(), st.edit_int, st.edit_upper, bindings::range(node, ctx),
	                                           st.edit_edge, spec->format, spec->clamp, /*focused=*/true, &ctx);
	st.tick.render_resp = r;
	if (r.changed) {
		st.tick.value_changed = true;
		st.tick.value_node = &node;
	}
	// `range_value` owns the select and horizontal encoders, not the gold knobs (`ui/widgets/oled/values.h`'s
	// note on the two `selectEncoderAction`s it ports); the select press that leaves the item is
	// this scene's, exactly as on a number screen.
	if (f.select_pressed()) {
		st.tick.render_resp.entered = true;
	}
	f.claim_turn(); // idempotent (`ui/widgets/core/frame_context.h` rule 2): `range_value` already claimed it above.
}

void MenuView::render_leaf_enum(MenuCore core, deluge::ui::widgets::oled::OledFrame& f, const Node& node) {
	MenuContext& ctx = core.ctx;
	MenuState& st = core.st;
	NodeText scratch;
	deluge::ui::widgets::oled::title(f, display_text(node, ValueTextUse::Title, ctx, scratch));

	std::string_view names_buf[kMaxDynamicNames];
	TextScratch names_scratch[kMaxDynamicNames];
	const size_t n = bindings::names(node, ctx, names_buf, names_scratch);

	// `enum_value` takes a `ListState` AND a `ScrollText` of its own and has no `focused`
	// parameter -- it owns the turn and the select itself (`enum_value` in `ui/widgets/oled/values.h`).
	const deluge::ui::widgets::core::Response r = deluge::ui::widgets::oled::enum_value(
	    f, deluge::ui::widgets::oled::menu_rect(f), st.enum_index, std::span<const std::string_view>{names_buf, n},
	    st.enum_list, st.enum_scroll,
	    /*wrap=*/false);
	st.tick.render_resp = r;
	if (r.changed) {
		st.tick.value_changed = true;
		st.tick.value_node = &node;
	}
}

void MenuView::render_leaf_toggle(MenuCore core, deluge::ui::widgets::oled::OledFrame& f, const Node& node) {
	MenuContext& ctx = core.ctx;
	MenuState& st = core.st;
	NodeText scratch;
	deluge::ui::widgets::oled::title(f, display_text(node, ValueTextUse::Title, ctx, scratch));

	TextScratch off_scratch;
	TextScratch on_scratch;
	const std::string_view off = text_of(nodes::kToggleWords[0], off_scratch);
	const std::string_view on = text_of(nodes::kToggleWords[1], on_scratch);

	// A `bool&`, no `focused`; a select press reports `entered` and leaves `changed` false
	// (`toggle` in `ui/widgets/oled/values.h`).
	const deluge::ui::widgets::core::Response r = deluge::ui::widgets::oled::toggle(
	    f, deluge::ui::widgets::oled::menu_rect(f), st.edit_bool, off, on, st.scroll[st.depth]);
	st.tick.render_resp = r;
	if (r.changed) {
		st.tick.value_changed = true;
		st.tick.value_node = &node;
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
		// A `DecimalWithoutScrolling` draws as an integer screen; `decimal_value` moves its cursor with the scroll.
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
