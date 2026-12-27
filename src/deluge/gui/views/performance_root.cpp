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
/// @brief The performance view's one instance, and the half of its focus the scene cannot take.

#include "gui/views/performance_root.h"
#include "definitions_cxx.hpp"
#include "gui/ui/shell_root_view.h"
#include "plugin/types/param.h"
#include "ports/view.h"
#include "ui/scenes/performance/performance_scene.h"
#include "ui/scenes/root_kinds.h"

#include "base/notify/dirty_set.h"
#include "board_config.h" // PLACE_SDRAM_BSS
#include "gui/ui/shell_runtime.h"
import std.compat;

// The root view's constraint is vacuous where the scene is only declared; the scene is complete here.
static_assert(deluge::gui::ui::RootSceneMembers<deluge::ui::scenes::performance::PerformanceScene>);

PLACE_SDRAM_BSS
deluge::gui::ui::ShellRootView<deluge::ui::scenes::performance::PerformanceScene, deluge::gui::ui::NoLegacyMembers>
    performanceView{&deluge::ui::scenes::performance::performance_scene,
	                deluge::ui::scenes::performance::kPerformanceSceneKind,
	                deluge::gui::ui::RootViewTraits{.type = UIType::PERFORMANCE, .triplets = true}};

bool performanceViewShowsParam(deluge::plugin::ParamId param, int32_t knob_pos) {
	if (!deluge::ports::view::root_is(deluge::ui::scenes::root_kind::kPerformance)) {
		return false;
	}
	auto& scene = deluge::ui::scenes::performance::performance_scene();
	const bool had = scene.state().fx_display.has_value();
	const bool shown = scene.showing_param(param, knob_pos);
	if (shown || had != scene.state().fx_display.has_value()) {
		// The redraw is the FX display's own when it shows the write: the notice drain's whole-screen render it causes
		// must not take it down.
		if (shown) {
			scene.expect_own_render();
		}
		deluge::base::notify::raise(deluge::base::notify::Dirty::Oled);
		deluge::gui::ui::ShellRuntime::armTickSoon();
	}
	return shown;
}

void performanceViewOpenedByKeyboard() {
	deluge::ui::scenes::performance::performance_scene().keyboard_peek_from(deluge::gui::ui::shellRuntime().nowMs());
}
