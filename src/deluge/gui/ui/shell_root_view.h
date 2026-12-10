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
/// @brief A legacy root view whose body is a scene: the scene sits at the bottom of the shared shell's stack, and the
///        view feeds it, ticks the shell and serves what the shell drew to legacy's renderers.

#include "base/notify/dirty_set.h"
#include "gui/ui/root_ui.h"
#include "gui/ui/shell_guest_services.h"
#include "gui/ui/shell_host/shell_host.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "hid/encoder_input.h"
#include "hid/led/pad_leds.h"
#include "model/clip/clip_minder.h"
#include "model/edits/clip_address_for.h"
#include "model/output.h"
#include "model/song/song.h"
#include "ui/shell/scene.h"
#include "ui/widgets/grid/effects.h"

#include <algorithm>
#include <concepts>
#include <cstdint>
#include <utility>

namespace deluge::gui::ui {

/// @brief What a root view answers about itself when legacy code asks it, which its scene cannot: the legacy view's
///        own answers. Where an answer depends on what the view shows, its hooks type answers instead (`NoRootHooks`).
struct RootViewTraits {
	/// What `getUIType()` answers, which legacy code compares.
	UIType type;
	/// What the gold knobs edit while the view is the root (`getUIModControllableContext`).
	UIModControllableContext knobs = UIModControllableContext::NONE;
	/// Whether the view is a clip screen: `toClipMinder()` answers its own `ClipMinder`, which is what
	/// `rootUIIsClipMinderScreen()` and the clip-screen arms of the menus, knobs and undo ask.
	bool clip_minder = false;
	/// `supportsTriplets()`.
	bool triplets = true;
	/// `getUIContextType()`, when the view answers it otherwise than its own type (the performance view: the session
	/// or the arranger it was entered from); null for its type.
	UIType (*context_type)() = nullptr;
	/// The view's own half of a gold knob's turn, after `root_knobs`' (`UI::modEncoderAction`), while it is the
	/// current UI; null for none.
	void (*mod_encoder_turned)() = nullptr;
	/// The view's own half of a gold knob's push, before `root_knobs`'; true takes the push from them. Null for none.
	bool (*mod_encoder_pushed)(uint8_t which, bool on) = nullptr;
	/// The view's own graphics routine (the legacy view's `graphicsRoutine`), while it is the current UI; null for
	/// none.
	void (*graphics_routine)() = nullptr;
};

/// @brief The legacy members a root view keeps for the code that still names them: none.
struct NoLegacyMembers {};

/// @brief A root view's per-call hooks: none.
///
/// The hook set every root shares. A hooks type declares any of these as static member functions, and the root view
/// calls each one it declares where `RootViewTraits` holds a constant or nothing:
/// * `static UIModControllableContext knobs_now()` -- what the gold knobs edit now, where it depends on what the view
///   shows (the automation view: the song's in the arrangement, the clip's otherwise); else `RootViewTraits::knobs`.
/// * `static bool clip_minder_now()` -- whether the view is a clip screen now; else `RootViewTraits::clip_minder`.
/// * `static bool mod_encoder_claimed(int32_t which, int32_t offset)` -- the view's own claim on a gold knob's turn,
///   ahead of `root_knobs`' (`UI::modEncoderAction`), whether or not it is the current UI (a menu over it hands it the
///   turn); true takes the turn. Else none.
/// * `static void opening()` -- what the view writes to the model as it opens, before its scene opens (`opened`,
///   `openedInBackground`). Else nothing.
/// The root view finds each by its concept below; a hooks type asserts the concept of every hook it declares, so a
/// misspelt name or a wrong signature fails to compile rather than going unused.
struct NoRootHooks {};

template <typename H>
concept HasKnobsNow = requires {
	{ H::knobs_now() } -> std::same_as<UIModControllableContext>;
};
template <typename H>
concept HasClipMinderNow = requires {
	{ H::clip_minder_now() } -> std::same_as<bool>;
};
template <typename H>
concept HasModEncoderClaimed = requires(int32_t which, int32_t offset) {
	{ H::mod_encoder_claimed(which, offset) } -> std::same_as<bool>;
};
template <typename H>
concept HasOpening = requires {
	{ H::opening() } -> std::same_as<void>;
};

/// @brief A legacy root view whose body is a scene.
///
/// The scene is the root of the shared shell (`ShellRuntime`): a menu the guest opens over this view goes on top of
/// it, and closes back to it. While this view is the current UI it feeds the shell like the guest does; while a menu
/// is open over it, the input the guest passes down to the root view (the menu's vertical turns, a button it hands on)
/// reaches the root scene alone; a pad the menu leaves closes the menu, as `main`'s does. The gold
/// knobs and the mod buttons are `root_knobs`' (the `UI` defaults), as under every legacy root view.
/// It is not a `TimelineView`: `toTimelineView()` answers null, so legacy's timeline arms (undo's scroll animation,
/// the triplets LED) are told apart and answered by the scene instead.
/// @tparam SceneT A root scene (`is_root()`) with `open(std::optional<project::ClipAddress>, const project::Song*)`
///                and `clip()`, the clip it shows.
/// @tparam LegacyMembers The members legacy code calls on the view by name, mixed in. While another root draws the
///         view's sidebar or runs its graphics routine by name (the automation view's arranger context), the view hands
///         both to the mixin's `render_sidebar_unhosted` and `graphics_routine_unhosted`, when it declares them.
/// @tparam Hooks The view's per-call hooks (`NoRootHooks`' set).
template <typename SceneT, typename LegacyMembers = NoLegacyMembers, typename Hooks = NoRootHooks>
class ShellRootView final : public RootUI, public LegacyMembers {
public:
	/// @brief What the root view does to the shared legacy `View` as its focus comes back (the knobs onto its clip),
	///        which the scene, below `View`, cannot.
	using FocusHook = void (*)();

	/// @param scene    The scene's singleton.
	/// @param kind     The kind it is registered under.
	/// @param traits   The legacy view's own answers about itself.
	/// @param focus    The `View` half of a focus coming back, or null.
	/// @param runtime  The shell it hosts the scene on.
	ShellRootView(SceneT& (*scene)(), deluge::ui::shell::SceneKind kind, RootViewTraits traits, FocusHook focus,
	              ShellRuntime& (*runtime)() = &shellRuntime)
	    : scene_(scene), kind_(kind), traits_(traits), focus_(focus), runtime_(runtime) {}

	/// @return The scene.
	[[nodiscard]] SceneT& scene() const { return scene_(); }

	bool opened() override {
		ShellRuntime& rt = runtime_();
		if constexpr (HasOpening<Hooks>) {
			Hooks::opening();
		}
		::Clip* clip = currentSong != nullptr ? currentSong->getCurrentClip() : nullptr;
		scene().open(clip != nullptr ? deluge::edits::clipAddressFor(*clip) : std::nullopt,
		             currentSong != nullptr ? &currentSong->project : nullptr);
		if (!rt.shell().stack().replace_root(deluge::ui::shell::SceneId{kind_, 0})) {
			return false;
		}
		rt.setRootHost(this);
		// What the guest holds about the root (the menus' greyout arm, the global controls' view): this view now.
		refreshShellRootFacts();
		rt.shell().boot();
		greyout_ = {};
		focusRegained();
		return true;
	}

	/// @brief The view swapped in as the root beneath a UI open over it (legacy's `openedInBackground`): the scene
	///        opens on the current clip at the shell's root, under what the shell already shows, with no focus.
	void openedInBackground() {
		ShellRuntime& rt = runtime_();
		if constexpr (HasOpening<Hooks>) {
			Hooks::opening();
		}
		::Clip* clip = currentSong != nullptr ? currentSong->getCurrentClip() : nullptr;
		scene().open(clip != nullptr ? deluge::edits::clipAddressFor(*clip) : std::nullopt,
		             currentSong != nullptr ? &currentSong->project : nullptr);
		if (!rt.shell().stack().insert_root(deluge::ui::shell::SceneId{kind_, 0})) {
			return;
		}
		rt.setRootHost(this);
		refreshShellRootFacts();
		greyout_ = {};
		deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
		deluge::base::notify::raise(deluge::base::notify::Dirty::GridSidebar);
		ShellRuntime::armTickSoon();
	}

	/// @brief Let the shell go of every button it holds that the hardware no longer does: one released while a legacy
	///        view was the root, or under a UI that closed, never reached the shell, which would read it held.
	void releaseStaleButtons() {
		ShellRuntime& rt = runtime_();
		rt.for_each_matrix_button([&rt](deluge::ui::shell::ButtonId b, uint8_t x, uint8_t y) {
			if (rt.shell().lowering().held().has(b) && !ShellRuntime::legacy_button_held(x, y)) {
				rt.feed(DelugeInputEvent{DELUGE_EVENT_BUTTON, x, y, 0});
			}
		});
	}

	void focusRegained() override {
		releaseStaleButtons();
		if (focus_ != nullptr) {
			focus_();
		}
		ShellRuntime& rt = runtime_();
		// The view showed whichever clip is current; undo comes back to it on another clip without opening it again.
		if (currentSong != nullptr) {
			::Clip* clip = currentSong->getCurrentClip();
			const std::optional<deluge::project::ClipAddress> at =
			    clip != nullptr ? deluge::edits::clipAddressFor(*clip) : std::nullopt;
			if (at != scene().clip()) {
				scene().open(at, &currentSong->project);
			}
		}
		if (rt.shell().stack().depth() > 0) {
			rt.shell().stack().input_top().on_resume();
		}
		// Legacy has drawn the pads and LEDs since the scene last sent them (the view before, a UI over this one), so
		// the next frame sends them all again.
		rt.surfaces().begin_session();
		deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
		deluge::base::notify::raise(deluge::base::notify::Dirty::GridSidebar);
		ShellRuntime::armTickSoon();
	}

	/// @brief The song's clip scroll and zoom changed under the view (an undo): the scene takes them, sliding, as
	///        `TimelineView::initiateXScroll` and `initiateXZoom` did.
	void navigationRestored() {
		scene().navigation_restored();
		ShellRuntime::armTickSoon();
	}

	ActionResult buttonAction(deluge::hid::Button b, bool on) override {
		const Cartesian xy = deluge::hid::button::toXY(b);
		const DelugeInputEvent ev{DELUGE_EVENT_BUTTON, static_cast<uint8_t>(xy.x), static_cast<uint8_t>(xy.y),
		                          static_cast<int16_t>(on ? 255 : 0)};
		if (!current()) {
			// Passed down from a menu open over this view: the root scene's alone.
			(void)runtime_().shell().route_to_root(
			    deluge::ui::shell::UiEvent{
			        .kind = deluge::ui::shell::UiEvent::Kind::Button, .on = on, .button = buttonAt(xy.x, xy.y)},
			    runtime_().nowMs());
			return ActionResult::DEALT_WITH;
		}
		if (b == deluge::hid::button::MOD_ENCODER_0 || b == deluge::hid::button::MOD_ENCODER_1) {
			// The gold knobs are `root_knobs`', as under every legacy root view: `Buttons::buttonAction`'s tail hands
			// the push to `modEncoderButtonAction`. The scene sees it as the press it is.
			(void)runtime_().shell().route_to_root(
			    deluge::ui::shell::UiEvent{
			        .kind = deluge::ui::shell::UiEvent::Kind::EncoderButton, .on = on, .button = buttonAt(xy.x, xy.y)},
			    runtime_().nowMs());
			ShellRuntime::armTickSoon();
			return ActionResult::NOT_DEALT_WITH;
		}
		runtime_().feed(ev);
		ShellRuntime::armTickSoon();
		// As the guest: the transport and SHIFT arms after the current UI's are legacy's tail, which the shell does
		// not take.
		return ActionResult::NOT_DEALT_WITH;
	}

	ActionResult padAction(int32_t x, int32_t y, int32_t velocity) override {
		if (!current()) {
			// A pad the UI over the view hands on: the release of a press that went live goes back the same way, so
			// the note ends and the live mark with it.
			if (velocity == 0
			    && runtime_().shell().release_live_pad(static_cast<uint8_t>(x), static_cast<uint8_t>(y),
			                                           runtime_().nowMs())) {
				ShellRuntime::armTickSoon();
				return ActionResult::DEALT_WITH;
			}
			(void)runtime_().shell().route_to_root(
			    deluge::ui::shell::UiEvent{.kind = deluge::ui::shell::UiEvent::Kind::Pad,
			                               .x = static_cast<uint8_t>(x),
			                               .y = static_cast<uint8_t>(y),
			                               .velocity = static_cast<uint8_t>(std::clamp<int32_t>(velocity, 0, 127)),
			                               .on = velocity != 0},
			    runtime_().nowMs());
			return ActionResult::DEALT_WITH;
		}
		// A pad the scene plays a note on reaches it now, as legacy's `padAction` sounded it (`Shell::live_pad_open`).
		const auto px = static_cast<uint8_t>(x);
		const auto py = static_cast<uint8_t>(y);
		if (runtime_().shell().live_pad_open(px, py, velocity != 0)) {
			(void)runtime_().shell().route_live_pad(px, py, static_cast<uint8_t>(std::clamp<int32_t>(velocity, 0, 127)),
			                                        runtime_().nowMs());
			ShellRuntime::armTickSoon();
			return ActionResult::DEALT_WITH;
		}
		runtime_().feedPad(px, py, velocity, false);
		ShellRuntime::armTickSoon();
		return ActionResult::DEALT_WITH;
	}

	ActionResult horizontalEncoderAction(int32_t offset) override {
		feedTurn(deluge::ui::widgets::core::EncoderRole::Horizontal, offset);
		return ActionResult::DEALT_WITH;
	}

	ActionResult verticalEncoderAction(int32_t offset) override {
		feedTurn(deluge::ui::widgets::core::EncoderRole::Vertical, offset);
		return ActionResult::DEALT_WITH;
	}

	void selectEncoderAction(int8_t offset) override {
		runtime_().feedDetents(deluge::ui::widgets::core::EncoderRole::Select, offset,
		                       deluge::hid::encoders::selectTurnTimeUs());
		ShellRuntime::armTickSoon();
	}

	/// @brief The scene draws on the shell's frames (`Scene::frame_driven`); a view whose legacy routine drove legacy
	///        views beneath it runs that half (`RootViewTraits::graphics_routine`). `UI::graphicsRoutine` would
	///        forward to the root view, which is this one. Run by name under another root, it is the mixin's.
	void graphicsRoutine() override {
		if constexpr (requires(LegacyMembers& m) { m.graphics_routine_unhosted(); }) {
			if (getRootUI() != this) {
				LegacyMembers::graphics_routine_unhosted();
				return;
			}
		}
		if (current()) {
			keys_over_ = false;
			if (traits_.graphics_routine != nullptr) {
				traits_.graphics_routine();
			}
			return;
		}
		// A UI over the view that draws a keyboard or a waveform on the main pads takes the tick squares off them as it
		// comes up, as legacy's keyboards and waveform navigator do.
		auto& stack = runtime_().shell().stack();
		const bool keys = stack.has_input_scene() && &stack.input_top() != &scene()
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
		// No owner: the notices are legacy's display's, as under every legacy root view (`notify_drain`).
		rt.tick(now, nullptr);
		// After the tick, which drew and sent the scene's frame: the view or UI a press asked for opens over it.
		deluge::gui::shell_host::dispatchRootViewOpens();
		if (legacyAnimating()) {
			return ActionResult::DEALT_WITH; // SESSION's transition has begun
		}
		rt.rearm(now, this);
		reassessGreyout();
		return ActionResult::DEALT_WITH;
	}

	bool renderMainPads(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
	                    uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth], bool drawUndefinedArea) override {
		(void)occupancyMask;
		(void)drawUndefinedArea;
		runtime_().copyGrid(whichRows, image, 0, kDisplayWidth);
		return true;
	}

	/// @brief The shell's sidebar; drawn by name under another root, the mixin's.
	bool renderSidebar(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
	                   uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth]) override {
		if constexpr (requires(LegacyMembers& m) { m.render_sidebar_unhosted(whichRows, image, occupancyMask); }) {
			if (getRootUI() != this) {
				return LegacyMembers::render_sidebar_unhosted(whichRows, image, occupancyMask);
			}
		}
		if (image == nullptr) {
			return true;
		}
		runtime_().copyGrid(whichRows, image, kDisplayWidth, kDisplayWidth + kSideBarWidth);
		if (occupancyMask != nullptr) {
			for (int32_t y = 0; y < kDisplayHeight; y++) {
				PadLEDs::refreshSidebarOccupancy(image[y], occupancyMask[y]);
			}
		}
		return true;
	}

	/// @brief The root scene's greyout while this view is the current UI (`ClipView::getGreyoutColsAndRows` asks
	///        `getCurrentUI() == this`); false, "obey the UI under me", otherwise or when it greys nothing.
	bool getGreyoutColsAndRows(uint32_t* cols, uint32_t* rows) override {
		const deluge::ui::widgets::grid::GreyoutMask mask = greyoutMask();
		if (mask.cols == 0 && mask.rows == 0) {
			return false;
		}
		*cols = mask.cols;
		*rows = mask.rows;
		return true;
	}

	void modEncoderAction(int32_t whichModEncoder, int32_t offset) override {
		if constexpr (HasModEncoderClaimed<Hooks>) {
			if (Hooks::mod_encoder_claimed(whichModEncoder, offset)) {
				ShellRuntime::armTickSoon();
				return;
			}
		}
		RootUI::modEncoderAction(whichModEncoder, offset);
		if (traits_.mod_encoder_turned != nullptr && current()) {
			traits_.mod_encoder_turned();
		}
	}

	void modEncoderButtonAction(uint8_t whichModEncoder, bool on) override {
		if (traits_.mod_encoder_pushed != nullptr && traits_.mod_encoder_pushed(whichModEncoder, on)) {
			return;
		}
		RootUI::modEncoderButtonAction(whichModEncoder, on);
	}

	ClipMinder* toClipMinder() override {
		bool clip_minder = traits_.clip_minder;
		if constexpr (HasClipMinderNow<Hooks>) {
			clip_minder = Hooks::clip_minder_now();
		}
		return clip_minder ? &minder_ : nullptr;
	}
	[[nodiscard]] bool supportsTriplets() const override { return traits_.triplets; }
	/// @brief The scene's own refusal of an undo or redo, where it keeps one (an arranger instance held).
	[[nodiscard]] bool refuses_reversion() const override {
		if constexpr (requires(const SceneT& s) { s.refuses_reversion(); }) {
			return scene().refuses_reversion();
		}
		else {
			return false;
		}
	}
	/// @brief The rows the scene does not show @p output on, which a UI over it about that output greys (the audio
	///        input's choice).
	uint32_t getGreyedOutRowsNotRepresentingOutput(Output* output) override {
		if constexpr (requires(const SceneT& s) { s.rows_not_showing(deluge::project::TrackId{}); }) {
			return output != nullptr && output->id() ? scene().rows_not_showing(deluge::project::TrackId{*output->id()})
			                                         : 0xFFFFFFFFu;
		}
		else {
			return RootUI::getGreyedOutRowsNotRepresentingOutput(output);
		}
	}
	[[nodiscard]] bool refuses_record_toggle() const override {
		if constexpr (requires(const SceneT& s) { s.refuses_record_toggle(); }) {
			return scene().refuses_record_toggle();
		}
		else {
			return false;
		}
	}
	UIModControllableContext getUIModControllableContext() override {
		if constexpr (HasKnobsNow<Hooks>) {
			return Hooks::knobs_now();
		}
		else {
			return traits_.knobs;
		}
	}

	/// @brief Redraw requests: the scene takes the model's changes itself (`Shell::apply_dirty`), so each only
	///        wakes the shell.
	/// @{
	void playbackEnded() override {
		if constexpr (requires(SceneT& s) { s.playback_ended(true); }) {
			scene().playback_ended(current());
		}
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

	/// @name MIDI learn: each offer goes to the input chain (the scene, then the services, the song view's learn among
	///       them), as the guest's does, and to legacy's own learn when nothing there takes it.
	/// @{
	bool noteOnReceivedForMidiLearn(MIDICable& cable, int32_t channelOrZone, int32_t note, int32_t velocity) override {
		using Kind = deluge::ui::shell::UiEvent::Kind;
		return runtime_().route_midi_learn(Kind::MidiNoteOn, cable, channelOrZone, note, velocity)
		       || RootUI::noteOnReceivedForMidiLearn(cable, channelOrZone, note, velocity);
	}
	bool pcReceivedForMidiLearn(MIDICable& cable, int32_t channel, int32_t program) override {
		using Kind = deluge::ui::shell::UiEvent::Kind;
		return runtime_().route_midi_learn(Kind::MidiProgramChange, cable, channel, program, 0)
		       || RootUI::pcReceivedForMidiLearn(cable, channel, program);
	}
	bool ccReceivedForMidiLearn(MIDICable& cable, int32_t channelOrZone, int32_t cc, int32_t value) override {
		using Kind = deluge::ui::shell::UiEvent::Kind;
		return runtime_().route_midi_learn(Kind::MidiCc, cable, channelOrZone, cc, value)
		       || RootUI::ccReceivedForMidiLearn(cable, channelOrZone, cc, value);
	}
	bool pitchBendReceivedForMidiLearn(MIDICable& cable, int32_t channel, uint8_t data1, uint8_t data2) override {
		using Kind = deluge::ui::shell::UiEvent::Kind;
		return runtime_().route_midi_learn(Kind::MidiPitchBend, cable, channel, data1, data2)
		       || RootUI::pitchBendReceivedForMidiLearn(cable, channel, data1, data2);
	}
	/// @}

	void renderOLED(deluge::hid::display::oled_canvas::Canvas& canvas) override {
		// Legacy's whole-screen render (`renderUIsForOled`: a UI over the view closed, a popup ended, a mod encoder's
		// push): a scene whose legacy view drew its own screen afresh there is told, and redraws on the next frame.
		if constexpr (requires(SceneT& s) { s.whole_screen_rendered(); }) {
			if (scene().whole_screen_rendered()) {
				deluge::base::notify::raise(deluge::base::notify::Dirty::Oled);
				ShellRuntime::armTickSoon();
			}
		}
		runtime_().copyOled(canvas);
	}

	UIType getUIType() override { return traits_.type; }
	UIType getUIContextType() override {
		return traits_.context_type != nullptr ? traits_.context_type() : traits_.type;
	}

private:
	/// @return The profile's button at matrix cell (@p x, @p y), or `None`.
	[[nodiscard]] deluge::ui::shell::ButtonId buttonAt(int32_t x, int32_t y) const {
		const deluge::ui::shell::BoardProfile& p = runtime_().shell().lowering().profile();
		const auto i = static_cast<size_t>(y) * p.button_cols + static_cast<size_t>(x);
		return x >= 0 && y >= 0 && i < p.button_by_matrix.size() ? p.button_by_matrix[i]
		                                                         : deluge::ui::shell::ButtonId::None;
	}

	/// @return Whether legacy's pads are animating away from or into a view (a clip collapsing into the song, an
	///         explode or implode).
	[[nodiscard]] static bool legacyAnimating() {
		return isUIModeActive(UI_MODE_AUDIO_CLIP_COLLAPSING) || isUIModeActive(UI_MODE_AUDIO_CLIP_EXPANDING)
		       || isUIModeActive(UI_MODE_INSTRUMENT_CLIP_COLLAPSING) || isUIModeActive(UI_MODE_EXPLODE_ANIMATION)
		       || isUIModeActive(UI_MODE_IMPLODE_ANIMATION);
	}

	/// @return Whether this view is the current UI (nothing open over it).
	[[nodiscard]] bool current() const { return getCurrentUI() == this; }

	/// @return While this view is current, the greyout of the topmost scene on its shell that greys (legacy's top-down
	///        `getUIGreyoutColsAndRows`): a menu the guest pushed over the root, else the root scene's own; nothing
	///        while a legacy UI is over the view (that UI answers).
	[[nodiscard]] deluge::ui::widgets::grid::GreyoutMask greyoutMask() const {
		return current() ? runtime_().shell().stack().topmost_greyout() : deluge::ui::widgets::grid::GreyoutMask{};
	}

	/// @brief Tell the pad driver when the greyout changed, as legacy's views do through `reassessGreyout`: at once
	///        where the scene says so (an overview appearing), fading otherwise.
	void reassessGreyout() {
		const deluge::ui::widgets::grid::GreyoutMask now = greyoutMask();
		if (now.cols == greyout_.cols && now.rows == greyout_.rows) {
			return;
		}
		greyout_ = now;
		const deluge::ui::shell::Scene* root = runtime_().shell().stack().root();
		PadLEDs::reassessGreyout(root != nullptr && root->greyout_changes_instantly());
	}

	/// @brief An encoder turn: fed while current, otherwise the root scene's alone.
	void feedTurn(deluge::ui::widgets::core::EncoderRole role, int32_t offset) {
		if (!current()) {
			(void)runtime_().shell().route_to_root(
			    deluge::ui::shell::UiEvent{.kind = deluge::ui::shell::UiEvent::Kind::Encoder,
			                               .encoder = role,
			                               .delta = static_cast<int8_t>(std::clamp<int32_t>(offset, -127, 127))},
			    runtime_().nowMs());
			return;
		}
		runtime_().feedDetents(role, offset);
		ShellRuntime::armTickSoon();
	}

	SceneT& (*scene_)();
	deluge::ui::shell::SceneKind kind_;
	RootViewTraits traits_;
	FocusHook focus_;
	ShellRuntime& (*runtime_)();
	/// What `toClipMinder()` answers when the view is a clip screen.
	ClipMinder minder_;
	/// A UI over the view draws its keys over the main pads, and has taken the tick squares off them.
	bool keys_over_ = false;
	/// The greyout the pad driver was last told of.
	deluge::ui::widgets::grid::GreyoutMask greyout_{};
};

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

/// @brief Gold knob @p which's push (@p on) or release handed to the root scene, whichever UI is current.
/// @return Whether the root scene took it.
inline bool routeGoldPushToRoot(int32_t which, bool on) {
	auto& rt = shellRuntime();
	return rt.shell().route_to_root(deluge::ui::shell::UiEvent{.kind = deluge::ui::shell::UiEvent::Kind::EncoderButton,
	                                                           .on = on,
	                                                           .button = which == 0
	                                                                         ? deluge::ui::shell::ButtonId::ModEnc0
	                                                                         : deluge::ui::shell::ButtonId::ModEnc1},
	                                rt.nowMs());
}

} // namespace deluge::gui::ui
