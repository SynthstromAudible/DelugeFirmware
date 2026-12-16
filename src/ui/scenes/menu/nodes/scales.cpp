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
/// @brief `ActiveScalesItem`'s members. See `ui/scenes/menu/nodes/scales.h`.

#include "ui/scenes/menu/nodes/scales.h"
#include "ui/scenes/menu/menu_state.h"
#include "ui/scenes/menu/nodes/detail.h"
#include "ui/shell/scene.h"
#include "ui/views/oled/menu.h"

#include "ui/scenes/menu/bindings.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/menu_scene.h"
#include "ui/scenes/profile.h"

#include "ui/widgets/core/response.h"
#include "ui/widgets/oled/frame.h"
#include "ui/widgets/oled/list.h"
#include "ui/widgets/oled/text.h"

#include "ui/gfx/oled/icons.h"

#include "music/scales.h"
#include "project/device_settings.h"
#include "project/song.h"
#include "ui/scenes/bind/device_reader.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace deluge::ui::scenes::menu::nodes {

namespace {

/// @brief The number of rows both items draw: one per built-in preset (`music/scales.h`), in menu order, and
///        nothing after them -- the user scale is not offered here, exactly as `ActiveScaleMenu::selectEncoderAction`'s
///        clamp to the last preset (`origin/main:src/deluge/gui/menu_item/active_scales.cpp`) says.
constexpr size_t kScaleRows = deluge::music::built_in_scales().size();

size_t depth_of(const MenuState& state) {
	return state.depth < kMenuDepth ? state.depth : 0;
}

/// @brief The song's row for preset scale @p index's toggle, "scales/disabled/<index>". Built once, so the request's
///        path outlives it.
std::string_view disabled_path(size_t index) {
	static const std::array<std::string, kScaleRows> paths = [] {
		std::array<std::string, kScaleRows> out;
		for (size_t i = 0; i < kScaleRows; i++) {
			out[i] = "scales/disabled/" + std::to_string(i);
		}
		return out;
	}();
	return paths[index];
}

/// @brief The display name of the preset at row @p index, below kScaleRows.
std::string_view scale_name(size_t index) {
	const deluge::music::ScaleRegistry& scales = deluge::music::built_in_scales();
	const std::optional<deluge::music::ScaleId> scale = scales.at(index);
	return scale ? scales.get(*scale).name : std::string_view{};
}

/// @brief The node on screen, so the item can draw its own title and name itself as the write's
///        target. The helper `nodes/dynamic.cpp` and `nodes/settings.cpp` keep.
const Node* focused_of(const MenuState& state) {
	return state.depth < kMenuDepth ? state.path[state.depth] : nullptr;
}

} // namespace

size_t preset_scale_names(const MenuContext& /*ctx*/, std::span<std::string_view> out) {
	const size_t count = std::min(kScaleRows, out.size());
	for (size_t i = 0; i < count; i++) {
		// The registry's names are string literals, so the views outlive the call.
		out[i] = scale_name(i);
	}
	return count;
}

bool ActiveScalesItem::is_disabled(const MenuContext& ctx, size_t index) const {
	// `ActiveScaleMenu::isDisabled` (`origin/main:src/deluge/gui/menu_item/active_scales.cpp`). The `else` arm's
	// `return false` is legacy's answer with no song loaded, and it is reproduced rather than
	// asserted away: the settings root resolves a context with a song, but the item must not
	// dereference a null one if it is ever opened without.
	if (index >= kScaleRows) {
		return false;
	}
	if (set_ == ScaleSet::Default) {
		// The device's row; not disabled where the context binds no device port.
		const std::optional<project::DevicePath> path = project::device_path::disabled_scale(index);
		return path.has_value() && bind::read_device_flag(ctx.ports.device, *path);
	}
	if (ctx.model != nullptr) {
		const std::optional<deluge::music::ScaleId> scale = deluge::music::built_in_scales().at(index);
		return scale && ctx.model->scale.disabled_scales.contains(*scale);
	}
	return false;
}

void ActiveScalesItem::set_disabled(const MenuContext& ctx, size_t index, bool value) const {
	// `ActiveScaleMenu::setDisabled` (`origin/main:src/deluge/gui/menu_item/active_scales.cpp`) writes the
	// song's flag only when a song exists; `write_song` is a silent no-op without a write port.
	if (index >= kScaleRows) {
		return;
	}
	if (set_ == ScaleSet::Default) {
		const std::optional<project::DevicePath> path = project::device_path::disabled_scale(index);
		if (path.has_value() && ctx.ports.device != nullptr) {
			(void)ctx.ports.device->write(*path, value ? 1 : 0);
		}
	}
	else {
		bindings::write_song(ctx, disabled_path(index), value ? 1 : 0);
	}
}

deluge::ui::views::oled::MenuList ActiveScalesItem::present(const MenuContext& ctx, const MenuState& state,
                                                            ScaleRows& rows) const {
	// `ActiveScaleMenu::drawPixelsForOled` (`origin/main:src/deluge/gui/menu_item/active_scales.cpp`): each scale's
	// name with a checked box unless it is disabled.
	for (size_t i = 0; i < kScaleRows; i++) {
		rows.rows[i] = {};
		rows.rows[i].label = scale_name(i);
		rows.rows[i].icon = is_disabled(ctx, i) ? &deluge::ui::gfx::oled::icons::uncheckedBox
		                                        : &deluge::ui::gfx::oled::icons::checkedBox;
		rows.rows[i].selectable = true;
	}
	return {.title = node_title(state, rows.title),
	        .rows = std::span<const deluge::ui::widgets::oled::ListRow>{rows.rows.data(), kScaleRows},
	        .accelerate = true};
}

deluge::ui::widgets::core::Response ActiveScalesItem::draw(deluge::ui::widgets::oled::OledFrame& f,
                                                           const MenuContext& ctx, MenuState& state) const {
	ScaleRows rows;
	const size_t d = depth_of(state);
	state.tick.render_resp =
	    deluge::ui::views::oled::menu_list(f, present(ctx, state, rows), state.list[d], state.scroll[d]);

	// A press toggles the scale under the cursor: `ActiveScaleMenu::selectButtonPress` flips the flag, which
	// `commit` writes (`value_changed`), and the item stays open.
	if (!state.tick.render_resp.entered) {
		return state.tick.render_resp;
	}
	state.tick.value_changed = true;
	state.tick.value_node = focused_of(state);
	state.tick.render_resp.entered = false;
	return state.tick.render_resp;
}

bool ActiveScalesItem::commit(const MenuContext& ctx, MenuState& state) const {
	// The cursor is the row, and it cannot have moved between the render that set `value_changed`
	// and this call: `after_render` runs immediately after, with no input in between.
	const size_t d = depth_of(state);
	const int32_t cursor = state.list[d].cursor;
	if (cursor < 0 || static_cast<size_t>(cursor) >= kScaleRows) {
		return true;
	}
	const size_t index = static_cast<size_t>(cursor);
	set_disabled(ctx, index, !is_disabled(ctx, index));
	return true;
}

deluge::ui::shell::Result ActiveScalesItem::handle(const deluge::ui::shell::UiEvent& /*event*/,
                                                   const deluge::ui::shell::UiContext& /*ui_ctx*/,
                                                   const MenuContext& /*ctx*/, MenuState& /*state*/) const {
	// `list` claims the turn and the select during the render, as every other list page here does.
	// Nothing left to consume.
	return {};
}

} // namespace deluge::ui::scenes::menu::nodes
