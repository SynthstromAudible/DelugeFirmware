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
/// @brief The SHIFT shortcut colour overlay. See `shortcut_overlay.h`.

#include "ui/scenes/menu/shortcut_overlay.h"

#include "instruments/classic/cables.h"
#include "project/device_settings.h"
#include "ui/scenes/menu/bindings.h"
#include "ui/scenes/menu/menu_core.h"
#include "ui/scenes/menu/menu_state.h"
#include "ui/scenes/menu/node.h"
#include "ui/scenes/menu/nodes/dx.h"
#include "ui/scenes/menu/nodes/patching.h"
#include "ui/scenes/menu/shortcuts.h"
#include "ui/scenes/menu/walk.h"
import std.compat;

import deluge.ui.gfx.grid.pad_grid;
import deluge.ui.gfx.palette;
import deluge.instruments.classic.params;
import deluge.ui.widgets.core.input;
import deluge.ui.views.grid.pad_image;

namespace deluge::ui::scenes::menu {

static_assert(kShortcutCols == deluge::ui::gfx::grid::kDelugeGrid.main_cols
                  && kShortcutRows == deluge::ui::gfx::grid::kDelugeGrid.rows,
              "the overlay's pad image covers exactly the shortcut map");

namespace {

namespace c = deluge::ui::gfx::colors;

constexpr gfx::Color kSample = c::green;
constexpr gfx::Color kMainOsc = c::blue;
constexpr gfx::Color kFmOsc = c::purple;
constexpr gfx::Color kSynthGlobal = c::amber;
constexpr gfx::Color kWaveshape = c::red;
constexpr gfx::Color kNoise = c::darkblue;
constexpr gfx::Color kEnv = c::green;
constexpr gfx::Color kLfo = c::pastel::green;
constexpr gfx::Color kArp = c::pastel::blue;
constexpr gfx::Color kSidechain = c::yellow_orange;
constexpr gfx::Color kFilter = c::red_orange;
constexpr gfx::Color kEq = c::magenta;
constexpr gfx::Color kFx = c::orange;
constexpr gfx::Color kReverb = c::red;
constexpr gfx::Color kDelay = c::cyan;
constexpr gfx::Color kNone = c::black;
constexpr gfx::Color kMeta = c::white;

} // namespace

// clang-format off
constexpr std::array<std::array<gfx::Color, kShortcutRows>, kShortcutCols> kShortcutColours = {{
    {{kSample,      kSample,      kSample,      kSample,      kSample,      kSample,    kSample,    kSample}},
    {{kSample,      kSample,      kSample,      kSample,      kSample,      kSample,    kSample,    kSample}},
    {{kMainOsc,     kMainOsc,     kMainOsc,     kMainOsc,     kMainOsc,     kMainOsc,   kMainOsc,   kNoise}},
    {{kMainOsc,     kMainOsc,     kMainOsc,     kMainOsc,     kMainOsc,     kMainOsc,   kMainOsc,   kMainOsc}},
    {{kFmOsc,       kFmOsc,       kNone,        kNone,        kFmOsc,       kFmOsc,     kNone,      kMeta}},
    {{kFmOsc,       kFmOsc,       kNone,        kNone,        kFmOsc,       kFmOsc,     kFmOsc,     kSynthGlobal}},
    {{kSynthGlobal, kSynthGlobal, kSynthGlobal, kSynthGlobal, kSynthGlobal, kWaveshape, kWaveshape, kWaveshape}},
    {{kSynthGlobal, kSynthGlobal, kSynthGlobal, kSynthGlobal, kSynthGlobal, kWaveshape, kWaveshape, kWaveshape}},
    {{kEnv,         kEnv,         kEnv,         kEnv,         kFilter,      kFilter,    kFilter,    kFilter}},
    {{kEnv,         kEnv,         kEnv,         kEnv,         kFilter,      kFilter,    kFilter,    kFilter}},
    {{kSidechain,   kSidechain,   kSidechain,   kSidechain,   kSidechain,   kSidechain, kEq,        kEq}},
    {{kArp,         kArp,         kArp,         kArp,         kArp,         kMeta,      kEq,        kEq}},
    {{kLfo,         kLfo,         kLfo,         kFx,          kFx,          kFx,        kFx,        kFx}},
    {{kLfo,         kLfo,         kLfo,         kReverb,      kReverb,      kReverb,    kReverb,    kReverb}},
    {{kDelay,       kDelay,       kDelay,       kDelay,       kDelay,       kNone,      kNone,      kNone}},
    {{kNone,        kSynthGlobal, kSynthGlobal, kSynthGlobal, kNone,        kNone,      kNone,      kNone}},
}};

// Rows bottom to top: the LFO, the pitch envelope and globals, then operators 1 to 6.
constexpr std::array<std::array<gfx::Color, kShortcutRows>, kShortcutCols> kDxShortcutColours = {{
    {{c::pastel::blue,  c::pastel::green, c::cyan,   c::cyan,   c::cyan,   c::cyan,   c::cyan,   c::cyan}},
    {{c::pastel::blue,  c::pastel::green, c::cyan,   c::cyan,   c::cyan,   c::cyan,   c::cyan,   c::cyan}},
    {{c::pastel::blue,  c::pastel::green, c::cyan,   c::cyan,   c::cyan,   c::cyan,   c::cyan,   c::cyan}},
    {{c::pastel::blue,  c::pastel::green, c::cyan,   c::cyan,   c::cyan,   c::cyan,   c::cyan,   c::cyan}},
    {{c::pastel::blue,  c::pastel::green, c::cyan,   c::cyan,   c::cyan,   c::cyan,   c::cyan,   c::cyan}},
    {{c::pastel::blue,  c::pastel::green, c::cyan,   c::cyan,   c::cyan,   c::cyan,   c::cyan,   c::cyan}},
    {{c::pastel::blue,  c::pastel::green, c::cyan,   c::cyan,   c::cyan,   c::cyan,   c::cyan,   c::cyan}},
    {{c::yellow_orange, c::pastel::green, c::cyan,   c::cyan,   c::cyan,   c::cyan,   c::cyan,   c::cyan}},
    {{kNone,            c::orange,        c::yellow, c::yellow, c::yellow, c::yellow, c::yellow, c::yellow}},
    {{kNone,            c::grey,          c::yellow, c::yellow, c::yellow, c::yellow, c::yellow, c::yellow}},
    {{kNone,            c::magenta,       c::yellow, c::yellow, c::yellow, c::yellow, c::yellow, c::yellow}},
    {{kNone,            kNone,            c::yellow, c::yellow, c::yellow, c::yellow, c::yellow, c::yellow}},
    {{kNone,            kNone,            c::yellow, c::yellow, c::yellow, c::yellow, c::yellow, c::yellow}},
    {{kNone,            kNone,            c::purple, c::purple, c::purple, c::purple, c::purple, c::purple}},
    {{kNone,            kNone,            c::purple, c::purple, c::purple, c::purple, c::purple, c::purple}},
    {{kNone,            kNone,            c::purple, c::purple, c::purple, c::purple, c::purple, c::purple}},
}};
// clang-format on

bool overlay_shown(const MenuContext& ctx, bool shift) {
	return ctx.shortcut_overlay && shift && ctx.root != MenuContext::Root::Settings
	       && ctx.root != MenuContext::Root::NoteEditor && ctx.root != MenuContext::Root::NoteRowEditor;
}

bool other_source_pad_held(const deluge::ui::widgets::core::PadMask& held, uint8_t x, uint8_t y) {
	for (uint8_t sx = kShortcutCols - 2; sx < kShortcutCols; sx++) {
		for (uint8_t sy = 0; sy < kShortcutRows; sy++) {
			if (is_patching_source_pad(sx, sy) && (sx != x || sy != y) && held.test(sx, sy)) {
				return true;
			}
		}
	}
	return false;
}

gfx::Color shortcut_colour(const MenuContext& ctx, project::ShortcutsVersion version, uint8_t x, uint8_t y,
                           bool ask_relevance) {
	const Node* node = shortcut_node(ctx.root, version, false, x, y);
	if (node == nullptr) {
		return kNone;
	}
	if (ask_relevance) {
		// `isRelevant(forThing, item, x % 2)`: an oscillator pair's two columns are asked for their own source.
		MenuContext source_ctx = ctx;
		source_ctx.source_index = static_cast<int8_t>(x % 2);
		if (!bindings::relevant(*node, source_ctx)) {
			return kNone;
		}
	}
	return kShortcutColours[x][y];
}

void fill_shortcut_colours(deluge::ui::views::grid::PadImage& image, const MenuContext& ctx) {
	const project::ShortcutsVersion version = shortcuts_version(ctx);
	for (uint8_t x = 0; x < kShortcutCols; x++) {
		for (uint8_t y = 0; y < kShortcutRows; y++) {
			image.pads[y][x] = shortcut_colour(ctx, version, x, y);
		}
	}
}

void fill_source_column(deluge::ui::views::grid::PadImage& image, const MenuContext& ctx, const MenuState& st,
                        const Node* focused, const deluge::ui::widgets::core::PadMask& held) {
	// A patched param, or a cable page patching `patching_param`; and a sound to patch on.
	if (focused == nullptr || (ctx.root != MenuContext::Root::Sound && ctx.root != MenuContext::Root::Drum)) {
		return;
	}
	int32_t param = 0;
	if (focused->bind.patch_destination.has_value()) {
		param = *focused->bind.patch_destination;
	}
	else if (focused->custom != nullptr && focused->custom->is_patch_cable()) {
		param = st.walk.patching_param;
	}
	else {
		return;
	}
	const bool is_volume =
	    param
	        == deluge::instruments::classic::cable_target_of(deluge::instruments::classic::params::kVolumePostFX)
	               .param_index()
	    || param
	           == deluge::instruments::classic::cable_target_of(
	                  deluge::instruments::classic::params::kVolumePostReverbSend)
	                  .param_index()
	    || param
	           == deluge::instruments::classic::cable_target_of(deluge::instruments::classic::params::kVolume)
	                  .param_index();
	const auto allowed = [&](PatchSource source, bool edits_range) {
		if (source >= PatchSource::None) {
			return false;
		}
		if (edits_range) {
			// `PatchCableStrength::checkPermissionToBeginSession`
			// (`origin/main:src/deluge/gui/menu_item/patch_cable_strength.cpp`) for a cable's range.
			return source < PatchSource::Envelope0
			       || param < deluge::instruments::classic::cable_target_of(
			                      deluge::instruments::classic::params::kFirstGlobalParam)
			                      .param_index();
		}
		// The volume triple takes the destination the source can reach.
		if (is_volume) {
			return patching::source_may_patch(ctx, source,
			                                  deluge::instruments::classic::cable_target_of(
			                                      deluge::instruments::classic::params::kVolumePostFX)
			                                      .param_index())
			       || patching::source_may_patch(
			           ctx, source,
			           deluge::instruments::classic::cable_target_of(deluge::instruments::classic::params::kVolume)
			               .param_index())
			       || patching::source_may_patch(ctx, source,
			                                     deluge::instruments::classic::cable_target_of(
			                                         deluge::instruments::classic::params::kVolumePostReverbSend)
			                                         .param_index());
		}
		return patching::source_may_patch(ctx, source, param);
	};
	const project::ShortcutsVersion version = shortcuts_version(ctx);
	for (uint8_t sx = 0; sx < 2; sx++) {
		const auto x = static_cast<uint8_t>(kShortcutCols - 2 + sx);
		for (uint8_t y = 0; y < kShortcutRows; y++) {
			const bool previous_held = other_source_pad_held(held, x, y);
			// The items from the focused one up answer what the pad patches to, while they defer.
			SourceTarget target = SourceTarget::Parameter;
			for (int32_t depth = st.depth; depth >= 0; depth--) {
				const Node* node = st.path[depth];
				if (node != nullptr && node->kind == Kind::Submenu) {
					node = is_horizontal(ctx, *node) ? child_at(ctx, *node, st.columns[depth].focused) : nullptr;
				}
				target = node != nullptr && node->custom != nullptr ? node->custom->source_target(previous_held)
				                                                    : SourceTarget::Parameter;
				if (target != SourceTarget::Parent) {
					break;
				}
			}
			const bool edits_range = target == SourceTarget::Range;
			if (allowed(patching::mod_source_shortcut(version, sx, y, false), edits_range)
			    || allowed(patching::mod_source_shortcut(version, sx, y, true), edits_range)) {
				image.pads[y][x] = c::blue;
			}
		}
	}
}

void fill_dx_shortcut_colours(deluge::ui::views::grid::PadImage& image) {
	for (uint8_t x = 0; x < kShortcutCols; x++) {
		for (uint8_t y = 0; y < kShortcutRows; y++) {
			image.pads[y][x] = kDxShortcutColours[x][y];
		}
	}
}

deluge::ui::views::grid::PadImage present_overlay(const MenuContext& ctx, const MenuState& st, const Node* focused,
                                                  const deluge::ui::widgets::core::PadMask& held) {
	deluge::ui::views::grid::PadImage image{};
	if (nodes::dx_pad_layout(ctx, st)) {
		fill_dx_shortcut_colours(image);
	}
	else {
		fill_shortcut_colours(image, ctx);
	}
	fill_source_column(image, ctx, st, focused, held);
	return image;
}

} // namespace deluge::ui::scenes::menu
