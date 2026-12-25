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
/// @brief The menu's shortcut pads. See `pads.h`.

#include "ui/scenes/menu/pads.h"

#include "project/device_settings.h"
#include "ui/scenes/menu/bindings.h"
#include "ui/scenes/menu/chains.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/menu_core.h"
#include "ui/scenes/menu/menu_scene.h" // is_automation_item
#include "ui/scenes/menu/menu_state.h"
#include "ui/scenes/menu/node.h"
#include "ui/scenes/menu/node_id.h"
#include "ui/scenes/menu/nodes/dx.h"
#include "ui/scenes/menu/nodes/patch_cables.h"
#include "ui/scenes/menu/nodes/patching.h"
#include "ui/scenes/menu/shortcut_overlay.h"
#include "ui/scenes/menu/surface_present.h"
#include "ui/scenes/menu/value_session.h"
#include "ui/scenes/menu/walk.h"

#include "base/notify/notice_queue.h"
#include "gui/l10n/strings.h"

#include "ui/scenes/menu/shortcut_blink.h"
#include "ui/scenes/menu/shortcuts.h"
#include "ui/shell/scene.h"
#include "ui/views/grid/blink.h"
#include "ui/widgets/grid/effects.h"
#include "ui/widgets/grid/frame.h"
import std.compat;
import deluge.base.numeric.int_limits;

namespace deluge::ui::scenes::menu {

using deluge::ui::shell::Action;
using deluge::ui::shell::Result;
using deluge::ui::shell::SceneId;
using deluge::ui::shell::SceneKind;
using deluge::ui::shell::UiContext;
using deluge::ui::shell::UiEvent;

void MenuPads::render_grid(MenuCore core, deluge::ui::widgets::grid::GridFrame& f, bool kit_global_latched) {
	MenuContext& ctx = core.ctx;
	MenuState& st = core.st;
	// Reads no input at all. That is what keeps "a scene reads any one input in at most one render pass per tick"
	// (`ui/shell/README.md`) true for a scene drawn on two surfaces: the OLED pass owns turn/select/back/edit, and this
	// pass owns nothing. It paints no pixel either: the shortcut blinks are pad flashes, as legacy's `blinkShortcut`
	// plays them (`origin/main:src/deluge/gui/ui/sound_editor.cpp`). Under a scene that takes the input -- the browser,
	// the slicer, a context menu -- the shortcut blinks are that scene's, or nobody's (`main`'s browser plays its own
	// exclusive one). The anchor is dropped so the cycle starts over when the menu is uncovered.
	st.blink_covered = f.covered;
	if (f.covered) {
		st.blink_node = nullptr;
		return;
	}
	const Node* node = pad_subject(ctx, st);
	if (node == nullptr) {
		return;
	}
	const uint32_t now = f.now_ms();
	const BlinkPlan plan = plan_blinks(ctx, st, *node, kit_global_latched);
	// An item that delays its blink (the patch cables list) starts over on every cursor move, as its own
	// `readValueAgain` restarts the wait, even when the plan stays the same.
	const uint16_t delay = node->custom != nullptr ? node->custom->blink_delay_ms() : 0;
	const int16_t cursor = st.list[st.depth].cursor;
	if (st.blink_node != node || st.blink_plan != plan || (delay != 0 && st.blink_cursor != cursor)) {
		st.blink_node = node;
		st.blink_plan = plan;
		st.blink_cursor = cursor;
		st.blink_anchor_ms = now + delay;
		st.blink_fired_step = base::numeric::kMaxOf<uint32_t>;
	}
	if (!plan.param.valid && !plan.any_source()) {
		return;
	}
	if (static_cast<int32_t>(st.blink_anchor_ms - now) > 0) {
		f.grid_gate().request_repaint_after(st.blink_anchor_ms - now, now);
		return;
	}
	// Legacy steps its counter on a timer and flashes once per step; a frame lands anywhere inside
	// a step, so the step is derived from the clock and flashed the first time a frame sees it.
	const deluge::ui::views::grid::BlinkPads pads = present_blinks(st, now);
	deluge::ui::views::grid::blink(f, pads);
	st.blink_fired_step = pads.step;
	// `next_timer()` answers one fixed interval for the whole scene, but the steps are unequal
	// (20 ms, then 180 ms), so this arms the grid's gate for the next step's edge itself -- the
	// grid's alone, since a blink changes no OLED pixel.
	f.grid_gate().request_repaint_after(ms_to_next_step(st.blink_anchor_ms, now), now);
}

namespace {

/// The randomizer trio, (15, 1..3): shortcuts when no item takes the source press.
bool is_randomizer_pad(uint8_t x, uint8_t y) {
	return x == kShortcutCols - 1 && y >= 1 && y <= 3;
}

/// `getParamKind() == Kind::PatchCable` for @p node.
bool is_patch_cable_item(const Node* node) {
	return node != nullptr && node->custom != nullptr && node->custom->is_patch_cable();
}

/// @brief The answer of the item at @p depth: a horizontal page answers for its focused column
///        (`Submenu::patchingSourceShortcutPress`), and a patched param through the regular source list, keeping its
///        own param selected only when the list opens a page (`PatchedParam::patchingSourceShortcutPress` in
///        `origin/main:src/deluge/gui/menu_item/patched_param.cpp`).
SourcePress answer_at(MenuCore core, uint8_t depth, PatchSource source, bool previous_held, const Node*& open) {
	MenuContext& ctx = core.ctx;
	MenuState& st = core.st;
	const Node* node = st.path[depth];
	if (node != nullptr && node->kind == Kind::Submenu) {
		node = is_horizontal(ctx, *node) ? child_at(ctx, *node, st.columns[depth].focused) : nullptr;
	}
	if (node == nullptr) {
		return SourcePress::Unhandled;
	}
	if (node->custom != nullptr) {
		return node->custom->source_press(ctx, st, source, previous_held, open);
	}
	if (node->bind.patch_destination.has_value()) {
		const uint8_t previous = st.walk.patching_param;
		st.walk.patching_param = *node->bind.patch_destination;
		const SourcePress r = nodes::kSourceSelectionRegularItem.source_press(ctx, st, source, previous_held, open);
		if (r != SourcePress::Open) {
			st.walk.patching_param = previous;
		}
		return r;
	}
	return SourcePress::Unhandled;
}

} // namespace

std::optional<Result> MenuPads::source_press(MenuCore core, MenuWalk& walk, ValueSession& session, uint8_t x, uint8_t y,
                                             const UiContext& ui) {
	MenuContext& ctx = core.ctx;
	MenuState& st = core.st;
	const uint8_t sx = x - (kShortcutCols - 2);
	const project::ShortcutsVersion version = shortcuts_version(ctx);
	PatchSource source = patching::mod_source_shortcut(version, sx, y, false);
	// A second press on the source a patch-cable page edits (its pad blinks white every cycle) takes the pad's second
	// layer, ENV3 for ENV1 (`SoundEditor::potentialShortcutPadAction` in
	// `origin/main:src/deluge/gui/ui/sound_editor.cpp`).
	const SourceBlink& blink = st.blink_plan.sources[sx][y];
	if (blink.freq_mask == 0 && blink.colour != deluge::ui::widgets::grid::FlashColour::Yellow
	    && is_patch_cable_item(focused_value(ctx, st))) {
		if (const PatchSource second = patching::mod_source_shortcut(version, sx, y, true);
		    second != PatchSource::NotAvailable) {
			source = second;
		}
	}
	Result handled;
	handled.handled = true;
	if (source >= PatchSource::None) {
		return handled;
	}
	const bool previous_held = other_source_pad_held(ui.held_pads, x, y);
	for (int32_t d = st.depth;; d--) {
		const Node* open = nullptr;
		const SourcePress answer = answer_at(core, static_cast<uint8_t>(d), source, previous_held, open);
		if (answer == SourcePress::GoUp) {
			if (d == 0) {
				// `exitCompletely()`.
				(void)handled.actions.try_push_back(
				    Action{.kind = Action::Kind::Remove, .pop_to = SceneKind::FirstApp});
				return handled;
			}
			continue;
		}
		if (answer != SourcePress::Open || open == nullptr || permission_for(*open, ctx) == Permission::No) {
			return std::nullopt;
		}
		for (int32_t i = d + 1; i <= st.depth && i < kMenuDepth; i++) {
			st.path[i] = nullptr;
		}
		st.depth = static_cast<uint8_t>(d);
		walk.descend_to(core, session, *open);
		(void)handled.actions.try_push_back(Action{.kind = Action::Kind::RepaintAll});
		return handled;
	}
}

std::optional<Result> MenuPads::handle_pad(MenuCore core, MenuWalk& walk, ValueSession& session, const UiEvent& event,
                                           const UiContext& ui) {
	MenuContext& ctx = core.ctx;
	MenuState& st = core.st;
	// The shortcut-pad jump. A `Pad` event is never masked (`ui/widgets/core/frame_context.h`, rule 4), so it always
	// arrives here. Legacy's gate (`SoundEditor::potentialShortcutPadAction`) is SHIFT, or an audition held over the
	// instrument clip view, a UI fact the host puts on the press itself (`UiEvent::shortcut_without_shift`).
	if (event.kind == UiEvent::Kind::Pad && event.on && (ui.shift || event.shortcut_without_shift)) {
		// Legacy's second-layer toggle (`SoundEditor::potentialShortcutPadAction` in
		// `origin/main:src/deluge/gui/ui/sound_editor.cpp`), which is a *double press of the focused item's own
		// shortcut pad* -- not shift, which is only the gate above. Pressing any other pad clears it, and a patch-cable
		// item never arms it.
		//
		// Scoped to the sound arm, because that is the only branch legacy touches `secondLayerShortcutsToggled` in (the
		// sound-checks arm of `SoundEditor::potentialShortcutPadAction`) and the only pair of roots with a second layer
		// at all. On any other root the flag is left exactly as it was, rather than being cleared by a press legacy
		// never looked at.
		const bool sound_arm = ctx.root == MenuContext::Root::Sound || ctx.root == MenuContext::Root::Drum;
		// An item with a pad layout of its own takes the press before it is a shortcut at all (the DX7 parameter page,
		// `isDxShortcutLayoutActive` ahead of every other sound check).
		if (const Node* page = focused(st); sound_arm && page != nullptr && page->kind == Kind::Custom
		                                    && page->custom != nullptr
		                                    && page->custom->shortcut_pad(ctx, st, event.x, event.y)) {
			Result r;
			r.handled = true;
			(void)r.actions.try_push_back(Action{.kind = Action::Kind::RepaintAll});
			return r;
		}
		// The patching-source column patches a source to the focused item before it is a shortcut at all.
		if (sound_arm && is_patching_source_pad(event.x, event.y)) {
			if (std::optional<Result> r = source_press(core, walk, session, event.x, event.y, ui)) {
				return r;
			}
		}
		// Only the regular shortcut cells and the randomizer trio of the source column touch the second layer.
		const bool toggles_layer =
		    sound_arm && (!is_patching_source_pad(event.x, event.y) || is_randomizer_pad(event.x, event.y));
		if (toggles_layer) {
			const Node* current = pad_subject(ctx, st);
			const ShortcutPos here =
			    current != nullptr ? shortcut_pos(ctx.root, shortcuts_version(ctx), *current) : ShortcutPos{};
			const bool same_pad = here.valid && here.x == event.x && here.y == event.y;
			// `getCurrentMenuItem()->getParamKind()`: on a horizontal page that is the focused
			// column's own when it is not a submenu (`Submenu::getParamKind`, `shouldForwardButtons`),
			// which is `focused_value()`.
			const Node* value = focused_value(ctx, st);
			st.second_layer = (same_pad && !is_patch_cable_item(value)) ? !st.second_layer : false;
		}

		const Node* target =
		    shortcut_node(ctx.root, shortcuts_version(ctx), toggles_layer && st.second_layer, event.x, event.y);
		// A `comingSoonMenu` cell pops its message ahead of every other check (`potentialShortcutPadAction`).
		if (target == nullptr && shortcut_coming_soon(ctx.root, event.x, event.y)) {
			deluge::base::notify::notice_string(static_cast<uint16_t>(deluge::l10n::String::STRING_FOR_UNIMPLEMENTED));
			Result r;
			r.handled = true;
			return r;
		}
		// Over the automation view only a param's shortcut is taken; any other is swallowed
		// (`potentialShortcutPadAction`'s `getParamKind() == Kind::NONE` refusal, ahead of `setup()`'s).
		if (target != nullptr && ctx.root_view == RootView::Automation && !is_automation_item(*target)) {
			Result r;
			r.handled = true;
			return r;
		}
		if (target != nullptr && !shortcut_applies(*target, ctx)) {
			const Node* fallback = nodes::dx_shortcut_fallback(*target, ctx, event.x);
			if (fallback == nullptr) {
				deluge::base::notify::notice_string(
				    static_cast<uint16_t>(deluge::l10n::String::STRING_FOR_PARAMETER_NOT_APPLICABLE));
				Result r;
				r.handled = true;
				return r;
			}
			target = fallback;
		}
		// A node the registry never numbered cannot be named in a `SceneId`, and `on_enter` would
		// refuse the id and roll the move back -- so the jump is simply not offered.
		const uint16_t id = target != nullptr ? arm_landing(ctx, *target) : 0;
		if (id != 0) {
			// `setup()` -> `beginScreen` -> `endScreen` ends the page being left
			// (`origin/main:src/deluge/gui/ui/sound_editor.cpp`), and `HorizontalMenu::endSession` cancels its
			// notification (`origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`).
			if (on_horizontal_page(ctx, st)) {
				cancel_notification();
			}
			// `Replace`, not an in-place re-target: `SceneId::arg` is how the shell spells which
			// node is open (`Shell::state_lines()` -> `app16/<id>`), and a path the scene moved
			// behind the stack's back would make that line lie. `on_enter` does the re-target on
			// the way back in, and `save_state`/`restore_state` carry what should survive.
			Result r;
			r.handled = true;
			(void)r.actions.try_push_back(
			    Action{.kind = Action::Kind::Replace, .id = SceneId{.kind = SceneKind::FirstApp, .arg = id}});
			return r;
		}
		return Result::unhandled();
	}
	return std::nullopt;
}

uint16_t MenuPads::arm_landing(const MenuContext& ctx, const Node& target) {
	landing_column_ = nullptr;
	if (const Node* page = shortcut_landing_page(ctx, target); page != nullptr && node_id(*page) != 0) {
		landing_column_ = &target;
		return node_id(*page);
	}
	return node_id(target);
}

uint16_t MenuPads::arm_landing_on(const Node& page, const Node& column) {
	landing_column_ = &column;
	return node_id(page);
}

deluge::ui::widgets::grid::GreyoutMask greyout_mask(const MenuContext& ctx, const MenuState& st) {
	// `SoundEditor::getGreyoutColsAndRows` (`origin/main:src/deluge/gui/ui/sound_editor.cpp`). The two arms that branch
	// on the root UI's type arrive as `MenuContext::root_greyout`. `doGreyout == false` is spelled as an all-zero mask,
	// which `greyout()` already reads as "grey nothing". Same reason as `leds()`: with no path there is no menu on
	// screen, so greying the grid under it would leave the base view dimmed with nothing over it.
	if (focused(st) == nullptr) {
		return {};
	}
	// The KEYBOARD_SCREEN and AUTOMATION arms, which branch on the root UI's type.
	if (ctx.root_greyout == MenuContext::RootGreyout::Nothing) {
		return {};
	}
	if (ctx.root_greyout == MenuContext::RootGreyout::SpareSidebar) {
		return {0xFFFFFFFCu, 0};
	}
	if (ctx.is_performance) {
		return {}; // the PERFORMANCE arm
	}
	// INSTRUMENT_CLIP's `inNoteEditor()` sub-arm: grey the sidebar only.
	if (ctx.root == MenuContext::Root::NoteEditor) {
		return {0x03, 0};
	}
	// INSTRUMENT_CLIP's `inNoteRowEditor()` sub-arm: don't grey out the note row editor.
	if (ctx.root == MenuContext::Root::NoteRowEditor) {
		return {};
	}
	// INSTRUMENT_CLIP's plain arm: the opener names the root UI; a context built without one reads it from the clip.
	if (ctx.root_greyout == MenuContext::RootGreyout::InstrumentClip
	    || (ctx.addresses.clip && !ctx.is_song_view && !ctx.is_audio_clip)) {
		return {0xFFFFFFFEu, 0};
	}
	// The default arm -- which is where an AUDIO_CLIP root UI lands too: legacy's switch has no
	// `UIType::AUDIO_CLIP` case, so an audio clip greys everything including the sidebar. Testing
	// `!is_audio_clip` above is what keeps it out of the INSTRUMENT_CLIP arm.
	return {0xFFFFFFFFu, 0};
}

std::optional<uint32_t> pad_next_timer(const MenuContext& ctx, const MenuState& st, bool kit_global_latched) {
	if (st.blink_covered) {
		return std::nullopt;
	}
	const Node* node = pad_subject(ctx, st);
	if (node == nullptr) {
		return std::nullopt;
	}
	const BlinkPlan plan = plan_blinks(ctx, st, *node, kit_global_latched);
	if (plan.any_source()) {
		return kSourceBlinkMs;
	}
	if (plan.param.valid) {
		return kShortcutBlinkMs;
	}
	return std::nullopt;
}

} // namespace deluge::ui::scenes::menu
