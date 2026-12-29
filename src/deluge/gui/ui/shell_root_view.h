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

#pragma once

/// @file
/// @brief The legacy root view: one host over whichever root scene sits at the bottom of the shared shell's stack. It
///        feeds the scene, ticks the shell and serves what the shell drew to legacy's renderers.

#include "base/notify/dirty_set.h"
#include "definitions_cxx.hpp"
#include "gui/ui/legacy_ui_modes.h"
#include "gui/ui/root_ui.h"
#include "gui/ui/shell_guest_services.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h"
#include "hid/buttons.h"
#include "hid/display/oled_canvas/canvas.h"
#include "hid/led/pad_leds.h"
#include "libdeluge/control_surface.h"
#include "model/clip/clip_minder.h"
#include "model/edits/clip_address_for.h"
#include "model/output.h"
#include "model/song/song.h"
#include "ports/clip_transition_running.h"
#include "ports/root_answers.h"
#include "ports/root_views.h"
#include "ports/vu_meter.h"
#include "project/clip_address.h"
#include "project/topology/ids.h"
#include "ui/scenes/root_scene.h"
#include "ui/scenes/services/clip_transition.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"
#include "ui/widgets/core/input.h"

#include "project/clip_address.h"
#include "project/topology/ids.h"
import std.compat;

import deluge.ui.gfx.grid.pad_grid;

namespace deluge::gui::ui {

/// @brief What a root view answers about itself when legacy code asks it, which its scene cannot: the legacy view's
///        own constant answers. An answer that depends on what the view shows is its scene's (`RootScene::root_facts`),
///        and so is its part in the host's steps (`RootScene`'s `root_*`).
struct RootViewTraits {
	/// What `getUIType()` answers, which legacy code compares.
	UIType type;
	/// `supportsTriplets()`.
	bool triplets = true;
};

/// @return The constant answers of the root view of @p kind.
[[nodiscard]] RootViewTraits root_view_traits(deluge::ui::shell::SceneKind kind);

/// @brief The legacy root view: whichever root scene is the root of the shared shell (`ShellRuntime`).
///
/// A menu the guest opens over the root goes on top of the scene, and closes back to it. While this view is the
/// current UI it feeds the shell like the guest does; while a menu is open over it, the input the guest passes down to
/// the root view (the menu's vertical turns, a button it hands on) reaches the root scene alone; a pad the menu leaves
/// closes the menu, as `main`'s does. The gold knobs and the mod buttons are `root_knobs`' (the `UI` defaults), as
/// under every legacy root view. Undo's scroll and zoom and the triplets LED, which `main` answers through its timeline
/// views, are the scene's.
class ShellRootView final : public RootUI {
public:
	/// @param runtime The shell it hosts the root scene on.
	explicit ShellRootView(ShellRuntime& (*runtime)() = &shellRuntime) : runtime_(runtime) {}

	/// @return The root scene; the view is up only while the stack has one.
	[[nodiscard]] deluge::ui::scenes::RootScene& rootScene() const {
		return *static_cast<deluge::ui::scenes::RootScene*>(runtime_().shell().stack().root());
	}

	/// @brief The root scene of @p kind opened as the root, on the current clip, and the view's focus taken.
	/// @return Whether the stack took it; false for a kind with no root scene.
	bool open(deluge::ui::shell::SceneKind kind) {
		ShellRuntime& rt = runtime_();
		if (!deluge::ui::scenes::open_root(rt.shell().stack(), kind, currentClip(), currentModel())) {
			return false;
		}
		rt.setRootHost(this);
		// What the guest holds about the root (the menus' greyout arm, the global controls' view): this view now.
		refreshShellRootFacts();
		rt.shell().boot();
		focusRegained();
		return true;
	}

	/// @brief The root scene of @p kind swapped in as the root beneath a UI open over it (legacy's
	///        `openedInBackground`): the scene opens on the current clip at the shell's root, under what the shell
	///        already shows, with no focus.
	void openInBackground(deluge::ui::shell::SceneKind kind) {
		ShellRuntime& rt = runtime_();
		if (!deluge::ui::scenes::open_root(rt.shell().stack(), kind, currentClip(), currentModel(), true)) {
			return;
		}
		rt.setRootHost(this);
		send_play_target(); // what PLAY starts from follows the shell's root
		refreshShellRootFacts();
		deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
		deluge::base::notify::raise(deluge::base::notify::Dirty::GridSidebar);
		ShellRuntime::armTickSoon();
	}

	/// @brief Bring the shell's held buttons to the hardware's. One released while a legacy view was the root, or under
	///        a UI that closed, never reached the shell: it is let go. One pressed there and still down (Y_ENC held
	///        into the view, which `main` reads from the hardware) is taken up with no event, so its press does not
	///        act again. SHIFT, which has its own latch, is taken up as the hardware holds it.
	void releaseStaleButtons() {
		ShellRuntime& rt = runtime_();
		rt.for_each_matrix_button([&rt](deluge::ui::shell::ButtonId b, uint8_t x, uint8_t y) {
			const bool hardware = ShellRuntime::legacy_button_held(x, y);
			if (rt.shell().lowering().held().has(b) && !hardware) {
				rt.feed(DelugeInputEvent{DELUGE_EVENT_BUTTON, x, y, 0});
			}
			else if (hardware && b != deluge::ui::shell::ButtonId::Shift) {
				rt.shell().lowering().adopt_held(b, rt.nowMs());
			}
		});
		if (const bool legacy_shift = Buttons::isShiftButtonPressed() || Buttons::isShiftStuck();
		    rt.shell().lowering().shift() != legacy_shift) {
			rt.shell().lowering().seed_shift(Buttons::isShiftButtonPressed(), Buttons::isShiftStuck(), rt.nowMs());
		}
	}

	void focusRegained() override {
		releaseStaleButtons();
		// The meter is not drawn until the view's next frame.
		deluge::ports::vu_meter().reset();
		rootScene().root_focus_regained();
		ShellRuntime& rt = runtime_();
		// The view showed whichever clip is current; undo comes back to it on another clip without opening it again.
		(void)followCurrentClip();
		if (rt.shell().stack().depth() > 0) {
			rt.shell().stack().input_top().on_resume();
		}
		deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
		deluge::base::notify::raise(deluge::base::notify::Dirty::GridSidebar);
		ShellRuntime::armTickSoon();
	}

	/// @brief Opens the scene on the current clip when it is open on another: one a kit swap handed the current clip
	///        on from (its copy), or an undo's original.
	/// @return Whether it opened again.
	bool followCurrentClip() {
		if (currentSong == nullptr) {
			return false;
		}
		::Clip* clip = currentSong->getCurrentClip();
		const std::optional<deluge::project::ClipAddress> at =
		    clip != nullptr ? deluge::edits::clipAddressFor(*clip) : std::nullopt;
		if (at == rootScene().clip()) {
			return false;
		}
		rootScene().open(at, &currentSong->project);
		return true;
	}

	/// @brief The song's clip scroll and zoom changed under the view (an undo): the scene takes them, sliding, as
	///        `TimelineView::initiateXScroll` and `initiateXZoom` did.
	void navigationRestored() {
		rootScene().navigation_restored();
		ShellRuntime::armTickSoon();
	}

	/// @brief The scene draws on the shell's frames (`Scene::frame_driven`); a view whose legacy routine drove legacy
	///        views beneath it runs that half (its `graphics_routine` hook). `UI::graphicsRoutine` would
	///        forward to the root view, which is this one.
	void graphicsRoutine() override {
		if (current()) {
			keys_over_ = false;
			rootScene().root_frame();
			return;
		}
		// A UI over the view that draws a keyboard or a waveform on the main pads takes the tick squares off them as it
		// comes up, as legacy's keyboards and waveform navigator do.
		auto& stack = runtime_().shell().stack();
		const bool keys = stack.has_input_scene() && &stack.input_top() != stack.root()
		                  && stack.input_top().is_grid_overlay()
		                  && (static_cast<uint8_t>(stack.input_top().pad_regions())
		                      & static_cast<uint8_t>(deluge::ui::shell::PadRegions::Main))
		                         != 0
		                  && clearsTickSquaresOver(std::to_underlying(stack.input_top().kind()));
		if (keys && !keys_over_) {
			PadLEDs::clearTickSquares(false);
		}
		keys_over_ = keys;
	}

	ActionResult timerCallback() override {
		// Legacy's pad animation from this view runs on the pads alone (`AudioClipView::graphicsRoutine` stood down):
		// the shell neither draws nor re-arms until it ends.
		if (legacyAnimating()) {
			return ActionResult::DEALT_WITH;
		}
		ShellRuntime& rt = runtime_();
		const uint32_t now = rt.nowMs();
		// The notices are this view's shell's while it is the current UI; one raised under a legacy UI over it waits.
		rt.tick(now, this);
		// After the tick, which drew and sent the scene's frame: the view or UI a press asked for opens over it.
		deluge::ports::dispatchRootViewOpens();
		if (legacyAnimating()) {
			return ActionResult::DEALT_WITH; // SESSION's transition has begun
		}
		rt.rearm(now, this);
		return ActionResult::DEALT_WITH;
	}

	ClipMinder* toClipMinder() override { return rootScene().root_facts().clip_minder ? &minder_ : nullptr; }
	[[nodiscard]] bool supportsTriplets() const override { return traits().triplets; }
	bool getAffectEntire() override { return deluge::ports::affect_entire(rootScene().root_facts().affect_entire); }
	/// @brief The scene's own refusal of an undo or redo, where it keeps one (an arranger instance held).
	[[nodiscard]] bool refuses_reversion() const override { return rootScene().refuses_reversion(); }
	/// @brief The rows the scene does not show @p output on, which a UI over it about that output greys (the audio
	///        input's choice).
	uint32_t getGreyedOutRowsNotRepresentingOutput(Output* output) override {
		return rootScene().rows_not_showing(
		    output != nullptr && output->id() ? std::optional{deluge::project::TrackId{*output->id()}} : std::nullopt);
	}
	[[nodiscard]] bool refuses_record_toggle() const override { return rootScene().refuses_record_toggle(); }
	UIModControllableContext getUIModControllableContext() override {
		return deluge::ports::knobs_context(rootScene().root_facts().knobs);
	}

	/// @brief Redraw requests: the scene takes the model's changes itself (`Shell::apply_dirty`), so each only
	///        wakes the shell.
	/// @{
	void notifyPlaybackBegun() override { rootScene().root_playback_changed(); }
	void playbackEnded() override {
		rootScene().playback_ended(current());
		rootScene().root_playback_changed();
		ShellRuntime::armTickSoon();
	}
	void clipNeedsReRendering(Clip* clip) override {
		(void)clip;
		ShellRuntime::armTickSoon();
	}
	void sampleNeedsReRendering(Sample* sample) override {
		(void)sample;
		ShellRuntime::armTickSoon();
	}
	void midiLearnFlash() override { ShellRuntime::armTickSoon(); }
	/// @}

	void renderOLED(deluge::hid::display::oled_canvas::Canvas& canvas) override {
		// Legacy's whole-screen render (`renderUIsForOled`: a UI over the view closed, a popup ended, a mod encoder's
		// push): a scene whose legacy view drew its own screen afresh there is told, and redraws on the next frame.
		if (rootScene().whole_screen_rendered(runtime_().nowMs())) {
			deluge::base::notify::raise(deluge::base::notify::Dirty::Oled);
			ShellRuntime::armTickSoon();
		}
	}

	UIType getUIType() override { return traits().type; }
	UIType getUIContextType() override { return deluge::ports::ui_context_type(rootScene().root_facts().view); }

	/// @name The root scene's own input, from a UI over the view that hands it on
	/// @{
	/// @return Whether the root scene of @p kind took the turn.
	bool routeTurnToScene(deluge::ui::shell::SceneKind kind, deluge::ui::widgets::core::EncoderRole role,
	                      int32_t offset) {
		return routeToScene(
		    kind, deluge::ui::shell::UiEvent{.kind = deluge::ui::shell::UiEvent::Kind::Encoder,
			                                 .encoder = role,
			                                 .delta = static_cast<int8_t>(std::clamp<int32_t>(offset, -127, 127))});
	}
	/// @return Whether the root scene of @p kind took the pad.
	bool routePadToScene(deluge::ui::shell::SceneKind kind, int32_t x, int32_t y, int32_t velocity) {
		return routeToScene(kind, padEvent(x, y, velocity));
	}
	/// @}

private:
	bool routeToScene(deluge::ui::shell::SceneKind kind, const deluge::ui::shell::UiEvent& event) {
		const bool handled = deliverToScene(kind, event);
		ShellRuntime::armTickSoon();
		return handled;
	}

	/// @return Whether legacy's pads are animating away from or into a view (a clip collapsing into the song, an
	///         explode or implode): not one the shell plays, which its tick draws.
	/// @brief The song's current clip, where the view opens.
	[[nodiscard]] static std::optional<deluge::project::ClipAddress> currentClip() {
		::Clip* const clip = currentSong != nullptr ? currentSong->getCurrentClip() : nullptr;
		return clip != nullptr ? deluge::edits::clipAddressFor(*clip) : std::nullopt;
	}
	/// @brief The song's model the view opens over.
	[[nodiscard]] static const deluge::project::Song* currentModel() {
		return currentSong != nullptr ? &currentSong->project : nullptr;
	}

	[[nodiscard]] static bool legacyAnimating() {
		using enum deluge::gui::ClipTransitionHold;
		const deluge::gui::ClipTransitionHold transition = deluge::gui::clip_transition_hold();
		return (transition == AudioClipCollapsing || transition == AudioClipExpanding
		        || transition == InstrumentClipCollapsing || transition == Explode || transition == Implode)
		       && !deluge::ui::scenes::services::clip_transition().running();
	}

	/// @return Whether this view is the current UI (nothing open over it).
	[[nodiscard]] bool current() const { return runtime_().currentHost() == this; }

	/// @brief @p event, which a UI names this view for, to the view's scene: through the shell's root while this view
	///        is the root, else to the scene itself on the current clip, as `main`'s UIs drive a view by name whichever
	///        view is the root (the preset browser's and the marker editor's clip view over the keyboard).
	/// @return Whether the scene took it.
	bool deliverToScene(deluge::ui::shell::SceneKind kind, const deluge::ui::shell::UiEvent& event) {
		ShellRuntime& rt = runtime_();
		if (rt.rootKind() == kind) {
			return rt.shell().route_to_root(event, rt.nowMs());
		}
		deluge::ui::scenes::RootScene* const scene = deluge::ui::scenes::root_scene_of(rt.shell().stack(), kind);
		if (currentSong == nullptr || scene == nullptr) {
			return false;
		}
		::Clip* clip = currentSong->getCurrentClip();
		const std::optional<deluge::project::ClipAddress> at =
		    clip != nullptr ? deluge::edits::clipAddressFor(*clip) : std::nullopt;
		if (at != scene->clip()) {
			scene->open(at, &currentSong->project);
		}
		return rt.shell().route_to(*scene, event, rt.nowMs());
	}

	/// @return The constant answers of the root view up now.
	[[nodiscard]] RootViewTraits traits() const {
		const std::optional<deluge::ui::shell::SceneKind> kind = runtime_().rootKind();
		return kind ? root_view_traits(*kind) : RootViewTraits{.type = UIType::NONE};
	}

	ShellRuntime& (*runtime_)();
	/// What `toClipMinder()` answers when the view is a clip screen.
	ClipMinder minder_;
	/// A UI over the view draws its keys over the main pads, and has taken the tick squares off them.
	bool keys_over_ = false;
};

/// @brief The root view: up while the shell's stack has a root scene.
extern ShellRootView shellRootView;

/// @brief Gold knob @p which's turn by @p offset handed to the root scene, whichever UI is current: for a root whose
///        own editor claims the gold knobs ahead of the shared ones.
/// @return Whether the root scene took it.
inline bool routeGoldTurnToRoot(int32_t which, int32_t offset) {
	auto& rt = shellRuntime();
	return rt.shell().route_to_root(
	    deluge::ui::shell::UiEvent{.kind = deluge::ui::shell::UiEvent::Kind::Encoder,
		                           .encoder = which == 0 ? deluge::ui::widgets::core::EncoderRole::GoldLower
		                                                 : deluge::ui::widgets::core::EncoderRole::GoldUpper,
		                           .delta = static_cast<int8_t>(std::clamp<int32_t>(offset, -127, 127))},
	    rt.nowMs());
}

} // namespace deluge::gui::ui
