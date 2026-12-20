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
#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "gui/ui/root_knobs.h"
#include "gui/ui/root_ui.h"
#include "gui/ui/shell_guest_services.h"
#include "gui/ui/shell_host/root_views.h"
#include "gui/ui/shell_pad_forward.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "hid/display/oled_canvas/canvas.h"
#include "hid/encoder_input.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "libdeluge/control_surface.h"
#include "model/clip/clip_minder.h"
#include "model/edits/clip_address_for.h"
#include "model/output.h"
#include "model/song/song.h"
#include "project/clip_address.h"
#include "project/topology/ids.h"
#include "ui/scenes/services/clip_transition.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"
#include "ui/widgets/core/input.h"
#include "ui/widgets/grid/effects.h"

#include "board_layout.hpp"
#include "project/clip_address.h"
#include "project/topology/ids.h"
import std.compat;

import deluge.ui.gfx.grid.pad_grid;

namespace deluge::gui::ui {

/// @brief What a root view answers about itself when legacy code asks it, which its scene cannot: the legacy view's
///        own constant answers. An answer that depends on what the view shows, and a step of the view's own beside
///        the shared ones, is a hook on its hooks type instead (`RootHooks`).
struct RootViewTraits {
	/// What `getUIType()` answers, which legacy code compares.
	UIType type;
	/// What the gold knobs edit while the view is the root (`getUIModControllableContext`), unless `knobs_now`.
	UIModControllableContext knobs = UIModControllableContext::NONE;
	/// Whether the view is a clip screen, unless `clip_minder_now`: `toClipMinder()` answers its own `ClipMinder`,
	/// which is what `rootUIIsClipMinderScreen()` and the clip-screen arms of the menus, knobs and undo ask.
	bool clip_minder = false;
	/// `supportsTriplets()`.
	bool triplets = true;
	/// Whether the view draws no pads while a clip collapses or implodes away from it: the pad driver draws that
	/// animation from the transition store.
	bool blank_while_leaving = false;
};

/// @brief The legacy members a root view keeps for the code that still names them: none.
struct NoLegacyMembers {};

/// @brief The names of the hooks a root view's hooks type provides, for its `hooks` list (`RootHooks`).
namespace root_hook {
struct KnobsNow;
struct ClipMinderNow;
struct ContextType;
struct Opening;
struct ModEncoderClaimed;
struct ModEncoderTurned;
struct ModEncoderPushed;
struct GraphicsRoutine;
struct AffectEntire;
struct PadTaken;
struct FocusRegained;
struct TempoEncoder;
struct ButtonTaken;
struct PlaybackChanged;
} // namespace root_hook

/// @brief A hooks type's list of the hooks it provides (`root_hook` names).
template <typename... Hook>
struct RootHookList {};

/// @brief The base of every root view's hooks type: the view's answers that depend on what it shows, and its own steps
///        beside the shared ones.
///
/// The hook set every root shares. A hooks type derives from `RootHooks`, declares any of these as static member
/// functions, and the root view calls each one it declares; a hook it does not declare falls back as said:
/// * `static UIModControllableContext knobs_now()` (`root_hook::KnobsNow`) -- what the gold knobs edit now
///   (`getUIModControllableContext`), where it depends on what the view shows (the automation view: the song's in the
///   arrangement, the clip's otherwise). Else `RootViewTraits::knobs`.
/// * `static bool clip_minder_now()` (`root_hook::ClipMinderNow`) -- whether the view is a clip screen now. Else
///   `RootViewTraits::clip_minder`.
/// * `static UIType context_type()` (`root_hook::ContextType`) -- `getUIContextType()`, where the view answers it
///   otherwise than its own type (the performance view: the session or the arranger it was entered from). Else
///   `RootViewTraits::type`.
/// * `static void opening()` (`root_hook::Opening`) -- what the view writes to the model as it opens, before its scene
///   opens (`opened`, `openedInBackground`). Else nothing.
/// * `static bool mod_encoder_claimed(int32_t which, int32_t offset)` (`root_hook::ModEncoderClaimed`) -- the view's
///   own claim on a gold knob's turn, ahead of `root_knobs`' (`UI::modEncoderAction`), whether or not it is the
///   current UI (a menu over it hands it the turn); true takes the turn. Else none.
/// * `static void mod_encoder_turned()` (`root_hook::ModEncoderTurned`) -- the view's own half of a gold knob's turn,
///   after `root_knobs`', while it is the current UI. Else nothing.
/// * `static bool mod_encoder_pushed(uint8_t which, bool on)` (`root_hook::ModEncoderPushed`) -- the view's own half
///   of a gold knob's push, before `root_knobs`'; true takes the push from them. Else none.
/// * `static void graphics_routine()` (`root_hook::GraphicsRoutine`) -- the view's own graphics routine (the legacy
///   view's `graphicsRoutine` halves outside the scene), while it is the current UI. Else nothing.
/// * `static bool affect_entire()` (`root_hook::AffectEntire`) -- `getAffectEntire()`, where the view answers it from
///   what it shows (the automation view: the arrangement, a kit's sound menu open over it, the clip's). Else
///   `RootUI`'s.
/// * `static bool pad_taken(int32_t x, int32_t y, int32_t velocity)` (`root_hook::PadTaken`) -- a pad the view hands
///   to a legacy path of its own ahead of the scene, whether or not it is the current UI; true takes the pad. Else
///   none.
/// * `static void focus_regained()` (`root_hook::FocusRegained`) -- the view's half of its focus coming back on the
///   shared legacy `View` (the knobs onto its clip), which the scene, below `View`, cannot take; after the shell's
///   held buttons are brought to the hardware's. Else nothing.
/// * `static ActionResult tempo_encoder(int8_t offset, bool encoder_pressed, bool shift_pressed)`
///   (`root_hook::TempoEncoder`) -- the view's use of a tempo encoder turn while it is the current UI
///   (`UI::tempoEncoderAction`); NOT_DEALT_WITH leaves it to the tempo. Else NOT_DEALT_WITH.
/// * `static bool button_taken(deluge::hid::Button b, bool on)` (`root_hook::ButtonTaken`) -- a button the scene takes
///   whole while the view is the current UI, so legacy's tail after the view (`Buttons::buttonAction`'s own arms) does
///   not run; asked after the press is fed to the shell. Else none.
/// * `static void playback_changed()` (`root_hook::PlaybackChanged`) -- the view's half of playback beginning or
///   ending (`notifyPlaybackBegun`, `playbackEnded`), whether or not it is the current UI. Else nothing.
///
/// The root view finds each hook by its concept below, by name and signature. C++ cannot list a type's static members,
/// so a hook whose name is misspelt would simply go uncalled; instead each hooks type names the hooks it means to
/// provide in `using hooks = RootHookList<...>`, and the root view refuses (`RootHooksType`) a hooks type whose list
/// names a hook it does not provide (a misspelt name, a wrong signature), that declares a member by a hook's name its
/// list leaves out (whatever its signature), or that has no list. A misspelt name left off the list is not caught: the
/// list is the statement of intent. Nor is an overloaded hook name left off the list (its address is ill-formed, so it
/// reads as unnamed): a hook is one static function, never an overload set.
struct RootHooks {};

/// @brief A root view's hooks: none.
struct NoRootHooks : RootHooks {
	using hooks = RootHookList<>;
};

template <typename H>
concept HasKnobsNow = requires {
	{ H::knobs_now() } -> std::same_as<UIModControllableContext>;
};
template <typename H>
concept HasClipMinderNow = requires {
	{ H::clip_minder_now() } -> std::same_as<bool>;
};
template <typename H>
concept HasContextType = requires {
	{ H::context_type() } -> std::same_as<UIType>;
};
template <typename H>
concept HasOpening = requires {
	{ H::opening() } -> std::same_as<void>;
};
template <typename H>
concept HasModEncoderClaimed = requires(int32_t which, int32_t offset) {
	{ H::mod_encoder_claimed(which, offset) } -> std::same_as<bool>;
};
template <typename H>
concept HasModEncoderTurned = requires {
	{ H::mod_encoder_turned() } -> std::same_as<void>;
};
template <typename H>
concept HasModEncoderPushed = requires(uint8_t which, bool on) {
	{ H::mod_encoder_pushed(which, on) } -> std::same_as<bool>;
};
template <typename H>
concept HasGraphicsRoutine = requires {
	{ H::graphics_routine() } -> std::same_as<void>;
};
template <typename H>
concept HasAffectEntire = requires {
	{ H::affect_entire() } -> std::same_as<bool>;
};
template <typename H>
concept HasFocusRegained = requires {
	{ H::focus_regained() } -> std::same_as<void>;
};
template <typename H>
concept HasPadTaken = requires(int32_t x, int32_t y, int32_t velocity) {
	{ H::pad_taken(x, y, velocity) } -> std::same_as<bool>;
};
template <typename H>
concept HasTempoEncoder = requires(int8_t offset, bool encoder_pressed, bool shift_pressed) {
	{ H::tempo_encoder(offset, encoder_pressed, shift_pressed) } -> std::same_as<ActionResult>;
};
template <typename H>
concept HasButtonTaken = requires(deluge::hid::Button b, bool on) {
	{ H::button_taken(b, on) } -> std::same_as<bool>;
};
template <typename H>
concept HasPlaybackChanged = requires {
	{ H::playback_changed() } -> std::same_as<void>;
};

/// @brief Whether hooks type @p H provides hook @p Hook (a `root_hook` name), by the hook's concept.
template <typename Hook, typename H>
inline constexpr bool kRootHookProvided = false;
template <typename H>
inline constexpr bool kRootHookProvided<root_hook::KnobsNow, H> = HasKnobsNow<H>;
template <typename H>
inline constexpr bool kRootHookProvided<root_hook::ClipMinderNow, H> = HasClipMinderNow<H>;
template <typename H>
inline constexpr bool kRootHookProvided<root_hook::ContextType, H> = HasContextType<H>;
template <typename H>
inline constexpr bool kRootHookProvided<root_hook::Opening, H> = HasOpening<H>;
template <typename H>
inline constexpr bool kRootHookProvided<root_hook::ModEncoderClaimed, H> = HasModEncoderClaimed<H>;
template <typename H>
inline constexpr bool kRootHookProvided<root_hook::ModEncoderTurned, H> = HasModEncoderTurned<H>;
template <typename H>
inline constexpr bool kRootHookProvided<root_hook::ModEncoderPushed, H> = HasModEncoderPushed<H>;
template <typename H>
inline constexpr bool kRootHookProvided<root_hook::GraphicsRoutine, H> = HasGraphicsRoutine<H>;
template <typename H>
inline constexpr bool kRootHookProvided<root_hook::AffectEntire, H> = HasAffectEntire<H>;
template <typename H>
inline constexpr bool kRootHookProvided<root_hook::PadTaken, H> = HasPadTaken<H>;
template <typename H>
inline constexpr bool kRootHookProvided<root_hook::FocusRegained, H> = HasFocusRegained<H>;
template <typename H>
inline constexpr bool kRootHookProvided<root_hook::TempoEncoder, H> = HasTempoEncoder<H>;
template <typename H>
inline constexpr bool kRootHookProvided<root_hook::ButtonTaken, H> = HasButtonTaken<H>;
template <typename H>
inline constexpr bool kRootHookProvided<root_hook::PlaybackChanged, H> = HasPlaybackChanged<H>;

/// @brief Whether hooks type @p H declares a member by hook @p Hook's name, whatever its signature.
template <typename Hook, typename H>
inline constexpr bool kRootHookNamed = false;
template <typename H>
inline constexpr bool kRootHookNamed<root_hook::KnobsNow, H> = requires { &H::knobs_now; };
template <typename H>
inline constexpr bool kRootHookNamed<root_hook::ClipMinderNow, H> = requires { &H::clip_minder_now; };
template <typename H>
inline constexpr bool kRootHookNamed<root_hook::ContextType, H> = requires { &H::context_type; };
template <typename H>
inline constexpr bool kRootHookNamed<root_hook::Opening, H> = requires { &H::opening; };
template <typename H>
inline constexpr bool kRootHookNamed<root_hook::ModEncoderClaimed, H> = requires { &H::mod_encoder_claimed; };
template <typename H>
inline constexpr bool kRootHookNamed<root_hook::ModEncoderTurned, H> = requires { &H::mod_encoder_turned; };
template <typename H>
inline constexpr bool kRootHookNamed<root_hook::ModEncoderPushed, H> = requires { &H::mod_encoder_pushed; };
template <typename H>
inline constexpr bool kRootHookNamed<root_hook::GraphicsRoutine, H> = requires { &H::graphics_routine; };
template <typename H>
inline constexpr bool kRootHookNamed<root_hook::AffectEntire, H> = requires { &H::affect_entire; };
template <typename H>
inline constexpr bool kRootHookNamed<root_hook::PadTaken, H> = requires { &H::pad_taken; };
template <typename H>
inline constexpr bool kRootHookNamed<root_hook::FocusRegained, H> = requires { &H::focus_regained; };
template <typename H>
inline constexpr bool kRootHookNamed<root_hook::TempoEncoder, H> = requires { &H::tempo_encoder; };
template <typename H>
inline constexpr bool kRootHookNamed<root_hook::ButtonTaken, H> = requires { &H::button_taken; };
template <typename H>
inline constexpr bool kRootHookNamed<root_hook::PlaybackChanged, H> = requires { &H::playback_changed; };

/// @brief Whether hook list @p List names @p Hook.
template <typename Hook, typename List>
inline constexpr bool kRootHookListed = false;
template <typename Hook, typename... Listed>
inline constexpr bool kRootHookListed<Hook, RootHookList<Listed...>> = (std::same_as<Hook, Listed> || ...);

/// @brief Whether @p H provides every hook in @p List.
template <typename List, typename H>
inline constexpr bool kRootHooksProvided = false;
template <typename... Listed, typename H>
inline constexpr bool kRootHooksProvided<RootHookList<Listed...>, H> = (kRootHookProvided<Listed, H> && ...);

/// @brief Whether @p H's `hooks` list names every hook in @p All that @p H declares a member by the name of, so a
///        named member with a wrong signature is listed and then refused as not provided.
template <typename All, typename H>
inline constexpr bool kRootHooksListed = false;
template <typename... Hook, typename H>
inline constexpr bool kRootHooksListed<RootHookList<Hook...>, H> =
    ((!kRootHookNamed<Hook, H> || kRootHookListed<Hook, typename H::hooks>) && ...);

/// @brief Every hook in the shared set.
using AllRootHooks =
    RootHookList<root_hook::KnobsNow, root_hook::ClipMinderNow, root_hook::ContextType, root_hook::Opening,
	             root_hook::ModEncoderClaimed, root_hook::ModEncoderTurned, root_hook::ModEncoderPushed,
	             root_hook::GraphicsRoutine, root_hook::AffectEntire, root_hook::PadTaken, root_hook::FocusRegained,
	             root_hook::TempoEncoder, root_hook::ButtonTaken, root_hook::PlaybackChanged>;

/// @brief A root view's hooks type: derived from `RootHooks`, with a `hooks` list that names exactly the hooks it
///        declares by name, each provided with its signature.
template <typename H>
concept RootHooksType = std::derived_from<H, RootHooks> && requires { typename H::hooks; }
                        && kRootHooksProvided<typename H::hooks, H> && kRootHooksListed<AllRootHooks, H>;

/// @brief Whether scene @p S, if it names the member a root view reads of it by name, gives it the signature the root
///        view reads: a member named with another signature would otherwise go unread. A scene need not have any of
///        them.
template <typename S>
concept RootSceneMembers =
    (!requires { &S::refuses_reversion; } || requires(const S& s) { { s.refuses_reversion() } -> std::same_as<bool>; })
    && (!requires { &S::refuses_record_toggle; }
        || requires(const S& s) { { s.refuses_record_toggle() } -> std::same_as<bool>; })
    && (!requires { &S::rows_not_showing; }
        || requires(const S& s, deluge::project::TrackId track) {
               { s.rows_not_showing(track) } -> std::same_as<uint32_t>;
           })
    && (!requires { &S::playback_ended; } || requires(S& s) { { s.playback_ended(true) } -> std::same_as<void>; });

/// @brief A legacy root view whose body is a scene.
///
/// The scene is the root of the shared shell (`ShellRuntime`): a menu the guest opens over this view goes on top of
/// it, and closes back to it. While this view is the current UI it feeds the shell like the guest does; while a menu
/// is open over it, the input the guest passes down to the root view (the menu's vertical turns, a button it hands on)
/// reaches the root scene alone; a pad the menu leaves closes the menu, as `main`'s does. The gold
/// knobs and the mod buttons are `root_knobs`' (the `UI` defaults), as under every legacy root view.
/// Undo's scroll and zoom and the triplets LED, which `main` answers through its timeline views, are the scene's.
/// @tparam SceneT A root scene (`is_root()`) with `open(std::optional<project::ClipAddress>, const project::Song*)`
///                and `clip()`, the clip it shows.
/// @tparam LegacyMembers The members legacy code calls on the view by name, mixed in. While another root runs the
///         view's graphics routine by name (the automation view's arranger context), the view hands it to the mixin's
///         `graphics_routine_unhosted`, when it declares one.
/// @tparam Hooks The view's hooks (`RootHooks`' set): a hooks type whose list names exactly the hooks it provides.
template <typename SceneT, typename LegacyMembers = NoLegacyMembers, RootHooksType Hooks = NoRootHooks>
requires RootSceneMembers<SceneT>
class ShellRootView final : public RootUI, public LegacyMembers {
public:
	/// @param scene    The scene's singleton.
	/// @param kind     The kind it is registered under.
	/// @param traits   The legacy view's own answers about itself.
	/// @param runtime  The shell it hosts the scene on.
	ShellRootView(SceneT& (*scene)(), deluge::ui::shell::SceneKind kind, RootViewTraits traits,
	              ShellRuntime& (*runtime)() = &shellRuntime)
	    : scene_(scene), kind_(kind), traits_(traits), runtime_(runtime) {}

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
		// A SAVE, LOAD or LEARN gesture ends with the UI that took it; the first render draws the VU meter afresh.
		for (const IndicatorLED led : {IndicatorLED::LOAD, IndicatorLED::SAVE, IndicatorLED::LEARN}) {
			indicator_leds::setLedState(led, false);
		}
		root_knobs::reset_vu_cache();
		if constexpr (HasFocusRegained<Hooks>) {
			Hooks::focus_regained();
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

	/// @brief Legacy's horizontal scroll under the view (a row-length turn's) has ended, as
	///        `TimelineView::scrollFinished` ends it: out of `UI_MODE_HORIZONTAL_SCROLL`, the scene's main pads written
	///        over the ones the scroll left (`main` asks for the main pads alone, `uiNeedsRendering(root, 0xFFFFFFFF,
	///        0)`).
	void scrollFinished() override {
		exitUIMode(UI_MODE_HORIZONTAL_SCROLL);
		runtime_().surfaces().take_grid();
		deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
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
		if constexpr (HasButtonTaken<Hooks>) {
			if (Hooks::button_taken(b, on)) {
				return ActionResult::DEALT_WITH;
			}
		}
		// As the guest: the transport and SHIFT arms after the current UI's are legacy's tail, which the shell does
		// not take.
		return ActionResult::NOT_DEALT_WITH;
	}

	ActionResult tempoEncoderAction(int8_t offset, bool encoderButtonPressed, bool shiftButtonPressed) override {
		noteTouched();
		if constexpr (HasTempoEncoder<Hooks>) {
			return Hooks::tempo_encoder(offset, encoderButtonPressed, shiftButtonPressed);
		}
		return ActionResult::NOT_DEALT_WITH;
	}

	/// @brief A mod button, which `Buttons::buttonAction` takes before the current UI's `buttonAction`: legacy's own
	///        handling of it (`root_knobs`), with the touch noted as every other control's is.
	void modButtonAction(uint8_t whichButton, bool on) override {
		noteTouched();
		RootUI::modButtonAction(whichButton, on);
	}

	ActionResult padAction(int32_t x, int32_t y, int32_t velocity) override {
		if constexpr (HasPadTaken<Hooks>) {
			if (Hooks::pad_taken(x, y, velocity)) {
				return ActionResult::DEALT_WITH;
			}
		}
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
				                           .velocity = padVelocity(velocity),
				                           .on = velocity != 0},
			    runtime_().nowMs());
			return ActionResult::DEALT_WITH;
		}
		if (!forwarding_ && settingsMenuOverRoot()) {
			// The settings menu over the view takes no pad: each goes where `main`'s `SoundEditor::padAction` sends it
			// (the view's own arm, or a press closing the menu), the view's own arm back here as a pad handed on.
			forwarding_ = true;
			(void)forwardGridPad(x, y, velocity);
			forwarding_ = false;
			ShellRuntime::armTickSoon();
			return ActionResult::DEALT_WITH;
		}
		if (forwarding_) {
			(void)runtime_().shell().route_to_root(
			    deluge::ui::shell::UiEvent{.kind = deluge::ui::shell::UiEvent::Kind::Pad,
				                           .x = static_cast<uint8_t>(x),
				                           .y = static_cast<uint8_t>(y),
				                           .velocity = padVelocity(velocity),
				                           .on = velocity != 0},
			    runtime_().nowMs());
			return ActionResult::DEALT_WITH;
		}
		// A pad the scene plays a note on reaches it now, as legacy's `padAction` sounded it (`Shell::live_pad_open`).
		const auto px = static_cast<uint8_t>(x);
		const auto py = static_cast<uint8_t>(y);
		if (runtime_().shell().live_pad_open(px, py, velocity != 0)) {
			(void)runtime_().shell().route_live_pad(px, py, padVelocity(velocity), runtime_().nowMs());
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
	///        views beneath it runs that half (its `graphics_routine` hook). `UI::graphicsRoutine` would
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
			if constexpr (HasGraphicsRoutine<Hooks>) {
				Hooks::graphics_routine();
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
		// The notices are this view's shell's while it is the current UI; one raised under a legacy UI over it waits.
		rt.tick(now, this);
		// A scene the view's own scene pushed over itself (a context menu) leaves the view's pads to legacy's walk, as
		// a menu the host opens over the view does: what the scene redrew under it goes out through this view's
		// renders.
		using deluge::ui::shell::holds;
		using deluge::ui::shell::PadRegions;
		if (const PadRegions redrawn = rt.surfaces().take_root_redraws(); redrawn != PadRegions::None) {
			uiNeedsRendering(this, holds(redrawn, PadRegions::Main) ? 0xFFFFFFFF : 0,
			                 holds(redrawn, PadRegions::Sidebar) ? 0xFFFFFFFF : 0);
		}
		// After the tick, which drew and sent the scene's frame: the view or UI a press asked for opens over it.
		deluge::gui::shell_host::dispatchRootViewOpens();
		if (legacyAnimating()) {
			return ActionResult::DEALT_WITH; // SESSION's transition has begun
		}
		rt.rearm(now, this);
		reassessGreyout();
		return ActionResult::DEALT_WITH;
	}

	bool renderMainPads(uint32_t whichRows, deluge::ui::gfx::Color image[][kDisplayWidth + kSideBarWidth],
	                    uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth], bool drawUndefinedArea) override {
		(void)occupancyMask;
		(void)drawUndefinedArea;
		if (leaving()) {
			return true;
		}
		runtime_().copyGrid(whichRows, image, 0, kDisplayWidth);
		return true;
	}

	/// @brief The shell's sidebar.
	bool renderSidebar(uint32_t whichRows, deluge::ui::gfx::Color image[][kDisplayWidth + kSideBarWidth],
	                   uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth]) override {
		if (image == nullptr || leaving()) {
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
		noteTouched();
		if constexpr (HasModEncoderClaimed<Hooks>) {
			if (Hooks::mod_encoder_claimed(whichModEncoder, offset)) {
				ShellRuntime::armTickSoon();
				return;
			}
		}
		RootUI::modEncoderAction(whichModEncoder, offset);
		if constexpr (HasModEncoderTurned<Hooks>) {
			if (current()) {
				Hooks::mod_encoder_turned();
			}
		}
	}

	void modEncoderButtonAction(uint8_t whichModEncoder, bool on) override {
		noteTouched();
		if constexpr (HasModEncoderPushed<Hooks>) {
			if (Hooks::mod_encoder_pushed(whichModEncoder, on)) {
				return;
			}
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
	bool getAffectEntire() override {
		if constexpr (HasAffectEntire<Hooks>) {
			return Hooks::affect_entire();
		}
		else {
			return RootUI::getAffectEntire();
		}
	}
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
	void notifyPlaybackBegun() override {
		if constexpr (HasPlaybackChanged<Hooks>) {
			Hooks::playback_changed();
		}
	}
	void playbackEnded() override {
		if constexpr (requires(SceneT& s) { s.playback_ended(true); }) {
			scene().playback_ended(current());
		}
		if constexpr (HasPlaybackChanged<Hooks>) {
			Hooks::playback_changed();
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
	bool noteOnReceivedForMidiLearn(deluge::midi::GroupRef from, int32_t channelOrZone, int32_t note,
	                                int32_t velocity) override {
		using Kind = deluge::ui::shell::UiEvent::Kind;
		return runtime_().route_midi_learn(Kind::MidiNoteOn, from, channelOrZone, note, velocity)
		       || RootUI::noteOnReceivedForMidiLearn(from, channelOrZone, note, velocity);
	}
	bool pcReceivedForMidiLearn(deluge::midi::GroupRef from, int32_t channel, int32_t program) override {
		using Kind = deluge::ui::shell::UiEvent::Kind;
		return runtime_().route_midi_learn(Kind::MidiProgramChange, from, channel, program, 0)
		       || RootUI::pcReceivedForMidiLearn(from, channel, program);
	}
	bool ccReceivedForMidiLearn(deluge::midi::GroupRef from, int32_t channelOrZone, int32_t cc,
	                            int32_t value) override {
		using Kind = deluge::ui::shell::UiEvent::Kind;
		return runtime_().route_midi_learn(Kind::MidiCc, from, channelOrZone, cc, value)
		       || RootUI::ccReceivedForMidiLearn(from, channelOrZone, cc, value);
	}
	bool pitchBendReceivedForMidiLearn(deluge::midi::GroupRef from, int32_t channel, uint8_t data1,
	                                   uint8_t data2) override {
		using Kind = deluge::ui::shell::UiEvent::Kind;
		return runtime_().route_midi_learn(Kind::MidiPitchBend, from, channel, data1, data2)
		       || RootUI::pitchBendReceivedForMidiLearn(from, channel, data1, data2);
	}
	/// @}

	void renderOLED(deluge::hid::display::oled_canvas::Canvas& canvas) override {
		// Legacy's whole-screen render (`renderUIsForOled`: a UI over the view closed, a popup ended, a mod encoder's
		// push): a scene whose legacy view drew its own screen afresh there is told, and redraws on the next frame.
		bool changed = false;
		if constexpr (requires(SceneT& s) { s.whole_screen_rendered(); }) {
			changed = scene().whole_screen_rendered();
		}
		else if constexpr (requires(SceneT& s, uint32_t now) { s.whole_screen_rendered(now); }) {
			changed = scene().whole_screen_rendered(runtime_().nowMs());
		}
		if (changed) {
			deluge::base::notify::raise(deluge::base::notify::Dirty::Oled);
			ShellRuntime::armTickSoon();
		}
		runtime_().copyOled(canvas);
	}

	UIType getUIType() override { return traits_.type; }
	UIType getUIContextType() override {
		if constexpr (HasContextType<Hooks>) {
			return Hooks::context_type();
		}
		else {
			return traits_.type;
		}
	}

	/// @name The root scene's own input, from a UI over the view that hands it on (the menu's note editors)
	/// @{
	/// @return Whether the root scene took the button's press (@p on) or release.
	bool routeButtonToScene(deluge::hid::Button b, bool on) {
		const Cartesian xy = deluge::hid::button::toXY(b);
		return routeToScene(deluge::ui::shell::UiEvent{
		    .kind = deluge::ui::shell::UiEvent::Kind::Button, .on = on, .button = buttonAt(xy.x, xy.y)});
	}
	/// @return Whether the root scene took the turn.
	bool routeTurnToScene(deluge::ui::widgets::core::EncoderRole role, int32_t offset) {
		return routeToScene(
		    deluge::ui::shell::UiEvent{.kind = deluge::ui::shell::UiEvent::Kind::Encoder,
			                           .encoder = role,
			                           .delta = static_cast<int8_t>(std::clamp<int32_t>(offset, -127, 127))});
	}
	/// @brief A pad's velocity as the scene reads it: the strike's own, or `USE_DEFAULT_VELOCITY` left whole so the
	///        instrument's default velocity sounds.
	static uint8_t padVelocity(int32_t velocity) {
		return velocity == USE_DEFAULT_VELOCITY ? static_cast<uint8_t>(USE_DEFAULT_VELOCITY)
		                                        : static_cast<uint8_t>(std::clamp<int32_t>(velocity, 0, 127));
	}
	/// @return Whether the root scene took the pad.
	bool routePadToScene(int32_t x, int32_t y, int32_t velocity) {
		return routeToScene(deluge::ui::shell::UiEvent{.kind = deluge::ui::shell::UiEvent::Kind::Pad,
		                                               .x = static_cast<uint8_t>(x),
		                                               .y = static_cast<uint8_t>(y),
		                                               .velocity = padVelocity(velocity),
		                                               .on = velocity != 0});
	}
	/// @}

private:
	bool routeToScene(const deluge::ui::shell::UiEvent& event) {
		const bool handled = deliverToScene(event);
		ShellRuntime::armTickSoon();
		return handled;
	}

	/// @return The profile's button at matrix cell (@p x, @p y), or `None`.
	[[nodiscard]] deluge::ui::shell::ButtonId buttonAt(int32_t x, int32_t y) const {
		const deluge::ui::shell::BoardProfile& p = runtime_().shell().lowering().profile();
		const auto i = static_cast<size_t>(y) * p.button_cols + static_cast<size_t>(x);
		return x >= 0 && y >= 0 && i < p.button_by_matrix.size() ? p.button_by_matrix[i]
		                                                         : deluge::ui::shell::ButtonId::None;
	}

	/// @return Whether legacy's pads are animating away from or into a view (a clip collapsing into the song, an
	///         explode or implode): not one the shell plays, which its tick draws.
	[[nodiscard]] static bool legacyAnimating() {
		return (isUIModeActive(UI_MODE_AUDIO_CLIP_COLLAPSING) || isUIModeActive(UI_MODE_AUDIO_CLIP_EXPANDING)
		        || isUIModeActive(UI_MODE_INSTRUMENT_CLIP_COLLAPSING) || isUIModeActive(UI_MODE_EXPLODE_ANIMATION)
		        || isUIModeActive(UI_MODE_IMPLODE_ANIMATION))
		       && !deluge::ui::scenes::services::clip_transition().running();
	}

	/// @return Whether a clip collapses or implodes away from this view while it draws nothing then: the pad driver's
	///         animation, not one the shell plays over the view's own frame.
	[[nodiscard]] bool leaving() const {
		return traits_.blank_while_leaving
		       && (isUIModeActive(UI_MODE_INSTRUMENT_CLIP_COLLAPSING) || isUIModeActive(UI_MODE_IMPLODE_ANIMATION))
		       && !deluge::ui::scenes::services::clip_transition().running();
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

	/// @brief A control the shell is not fed through was touched: the screensaver wakes and re-arms as for the ones it
	/// is
	///        (`Shell::note_activity`), where legacy's `dispatchInputEvent` and `interpretEncoders` note every one.
	void noteTouched() { runtime_().shell().note_activity(runtime_().nowMs()); }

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

	/// @brief @p event, which a UI names this view for, to the view's scene: through the shell's root while this view
	///        is the root, else to the scene itself on the current clip, as `main`'s UIs drive a view by name whichever
	///        view is the root (the preset browser's and the marker editor's clip view over the keyboard).
	/// @return Whether the scene took it.
	bool deliverToScene(const deluge::ui::shell::UiEvent& event) {
		ShellRuntime& rt = runtime_();
		if (getRootUI() == this) {
			return rt.shell().route_to_root(event, rt.nowMs());
		}
		if (currentSong == nullptr) {
			return false;
		}
		::Clip* clip = currentSong->getCurrentClip();
		const std::optional<deluge::project::ClipAddress> at =
		    clip != nullptr ? deluge::edits::clipAddressFor(*clip) : std::nullopt;
		if (at != scene().clip()) {
			scene().open(at, &currentSong->project);
		}
		return rt.shell().route_to(scene(), event, rt.nowMs());
	}

	SceneT& (*scene_)();
	deluge::ui::shell::SceneKind kind_;
	RootViewTraits traits_;
	ShellRuntime& (*runtime_)();
	/// What `toClipMinder()` answers when the view is a clip screen.
	ClipMinder minder_;
	/// A UI over the view draws its keys over the main pads, and has taken the tick squares off them.
	bool keys_over_ = false;
	/// The greyout the pad driver was last told of.
	deluge::ui::widgets::grid::GreyoutMask greyout_{};
	/// A pad the settings menu over the view handed on is on its way back here: it is the view's own.
	bool forwarding_ = false;
};

/// @brief A root scene's pads, @p pads, into the transition store from row @p first on: every lit pad occupied, the
///        sidebar's occupancy as `PadLEDs` reads it. Row `kDisplayHeight` on is what a fade ends on.
inline void padsIntoTransitionStore(const deluge::ui::gfx::grid::PadGrid& pads, int32_t first) {
	for (int32_t y = 0; y < kDisplayHeight; ++y) {
		deluge::ui::gfx::Color* const row = PadLEDs::imageStore[first + y];
		uint8_t* const occupancy = PadLEDs::occupancyMaskStore[first + y];
		for (int32_t x = 0; x < kDisplayWidth + kSideBarWidth; ++x) {
			row[x] = pads.at(static_cast<uint8_t>(x), static_cast<uint8_t>(y));
		}
		for (int32_t x = 0; x < kDisplayWidth; ++x) {
			occupancy[x] = row[x] != deluge::ui::gfx::Color{} ? 64 : 0;
		}
		PadLEDs::refreshSidebarOccupancy(row, occupancy);
	}
}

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
