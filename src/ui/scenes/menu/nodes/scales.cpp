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
/// @brief `ActiveScalesItem`'s members. See `scales.h`.

#include "ui/scenes/menu/nodes/scales.h"

#include "ui/scenes/menu/bindings.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/menu_scene.h"
#include "ui/scenes/profile.h"

#include "ui/widgets/oled/list.h"
#include "ui/widgets/oled/text.h"

#include "ui/gfx/oled/icons.h"

#include "music/preset_scales.h"
#include "project/device_settings.h"
#include "project/song.h"
#include "ui/scenes/bind/device_reader.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace deluge::ui::scenes::menu::nodes {

namespace {

/// @brief The number of rows both items draw: `PresetScale` 0 .. `LAST_PRESET_SCALE`
///        (`music/preset_scales.h`).
///
/// `NUM_PRESET_SCALES` is `LAST_PRESET_SCALE + 1`, i.e. the preset scales and nothing after them -- `USER_SCALE` and
/// the rest of `NUM_SCALELIKE` are not offered here, exactly as `ActiveScaleMenu::selectEncoderAction`'s clamp to
/// `LAST_PRESET_SCALE` (`origin/main:src/deluge/gui/menu_item/active_scales.cpp`) says.
constexpr size_t kScaleRows = deluge::music::NUM_PRESET_SCALES;
static_assert(kScaleRows == static_cast<size_t>(deluge::music::LAST_PRESET_SCALE) + 1,
              "the row count must be the closed range legacy's clamp allows, or the last scale is "
              "unreachable (too few) or a non-preset scalelike leaks in (too many)");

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

/// @brief The node on screen, so the item can draw its own title and name itself as the write's
///        target. The helper `nodes/dynamic.cpp` and `nodes/settings.cpp` keep.
const Node* focused_of(const MenuState& state) {
	return state.depth < kMenuDepth ? state.path[state.depth] : nullptr;
}

} // namespace

size_t preset_scale_names(const MenuContext& /*ctx*/, std::span<std::string_view> out) {
	const size_t count = std::min(kScaleRows, out.size());
	for (size_t i = 0; i < count; i++) {
		// `scalelikeNames` holds `char const*` with static storage, so the views outlive the call.
		out[i] = std::string_view{deluge::music::scalelikeNames[i]};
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
		return ctx.model->scale.disabled_preset_scales[index];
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

deluge::ui::widgets::core::Response ActiveScalesItem::draw(deluge::ui::widgets::oled::OledFrame& f,
                                                           const MenuContext& ctx, MenuState& state) const {
	// `MenuItem::renderOLED` (`origin/main:src/deluge/gui/menu_item/menu_item.cpp`) draws the screen title and then
	// calls `drawPixelsForOled`; `ActiveScaleMenu` overrides only the second, so the title is legacy's too.
	// (`drawName()` is overridden to nothing, `origin/main:src/deluge/gui/menu_item/active_scales.cpp`, which is the
	// 7SEG path.)
	const Node* node = focused_of(state);
	deluge::ui::shell::TextScratch scratch;
	deluge::ui::widgets::oled::title(f, node != nullptr ? deluge_profile().text_or_digits(node->title, scratch)
	                                                    : std::string_view{});

	// `drawSubmenuItemsForOled` (`origin/main:src/deluge/gui/menu_item/active_scales.cpp`): one row per scale, the name
	// clipped short of the box, and a checked or unchecked box at the right. `list` owns the window, the highlight and
	// the focused row's side scroller -- see `scales.h` for why that is the same renderer and not merely a similar one.
	deluge::ui::widgets::oled::ListRow rows[kScaleRows];
	for (size_t i = 0; i < kScaleRows; i++) {
		// `scalelikeNames` holds `char const*` with static storage (`music/preset_scales.h`),
		// so the view outlives this frame.
		rows[i].label = std::string_view{deluge::music::scalelikeNames[i]};
		rows[i].icon = is_disabled(ctx, i) ? &deluge::ui::gfx::oled::icons::uncheckedBox
		                                   : &deluge::ui::gfx::oled::icons::checkedBox;
		rows[i].selectable = true;
	}

	const size_t d = depth_of(state);
	state.tick.render_resp = deluge::ui::widgets::oled::list(
	    f, deluge::ui::widgets::oled::menu_rect(f), state.list[d],
	    std::span<const deluge::ui::widgets::oled::ListRow>{rows, kScaleRows}, state.scroll[d],
	    /*allow_motion=*/true, /*accelerate=*/true);

	if (!state.tick.render_resp.entered) {
		return state.tick.render_resp;
	}

	// `selectButtonPress` (`origin/main:src/deluge/gui/menu_item/active_scales.cpp`): flip the bit and return
	// `NO_NAVIGATION`. The flip itself is `commit()`'s -- a render may not write the model -- and clearing `entered` is
	// how this item says it consumed the press, so `after_render`'s leaf arm does not ascend out of a page legacy stays
	// on. Same two moves as `PerformEditorItem` (`nodes/actions.cpp`).
	state.tick.value_changed = true;
	state.tick.value_node = node;
	state.tick.render_resp.entered = false;
	return state.tick.render_resp;
}

void ActiveScalesItem::commit(const MenuContext& ctx, MenuState& state) const {
	// The cursor is the row, and it cannot have moved between the render that set `value_changed`
	// and this call: `after_render` runs immediately after, with no input in between.
	const size_t d = depth_of(state);
	const int32_t cursor = state.list[d].cursor;
	if (cursor < 0 || static_cast<size_t>(cursor) >= kScaleRows) {
		return;
	}
	const size_t index = static_cast<size_t>(cursor);
	set_disabled(ctx, index, !is_disabled(ctx, index));
}

deluge::ui::shell::Result ActiveScalesItem::handle(const deluge::ui::shell::UiEvent& /*event*/,
                                                   const deluge::ui::shell::UiContext& /*ui_ctx*/,
                                                   const MenuContext& /*ctx*/, MenuState& /*state*/) const {
	// `list` claims the turn and the select during the render, as every other list page here does.
	// Nothing left to consume.
	return {};
}

} // namespace deluge::ui::scenes::menu::nodes
