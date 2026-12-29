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

#include "gui/ui/shell_host_ui.h"
#include "base/notify/dirty_set.h"
#include "board_config.h"
#include "definitions_cxx.hpp"
#include "gui/ui/legacy_ui_modes.h"
#include "gui/ui/root_ui.h" // IWYU pragma: keep — host: static_cast from 'RootUI *' to 'const ::UI *', which are not related by inheritance, is not allowed
#include "gui/ui/shell_runtime.h"
#include "gui/ui/shell_slice_ops.h"
#include "gui/ui/ui.h"
#include "ports/note_edit_seam.h"
#include "ports/root_views.h"

#include "base/notify/notice_queue.h"
#include "base/notify/outcome.h"
#include "gui/ui/shell_action_dispatch.h"
#include "gui/ui/shell_automation_glue.h"
#include "gui/ui/shell_drum_creator.h"
#include "gui/ui/shell_guest_services.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "hid/display/oled_canvas/canvas.h"
#include "model/settings/runtime_feature_settings.h"
#include "ports/browser_host.h"
#include "ports/view.h"
#include "ui/scenes/context_menu/context_menu_scene.h"
#include "ui/scenes/menu/menu_scene.h"
#include "ui/shell/gesture.h"
#include "ui/shell/host_forwards.h"
#include "ui/shell/profile.h"
#include "ui/shell/router.h"
#include "ui/shell/scene.h"
#include "ui/shell/shell.h"
#include "ui/widgets/core/input.h"
#include "util/shell_slice_out.h"

#include "board_config.h"
import std.compat;

import deluge.midi.device;
import deluge.ui.gfx.color;
import deluge.ui.gfx.oled.geometry;
import deluge.base.contract;
import deluge.base.numeric.int_limits;

namespace {
/// What the menu edits with held under a select turn: `origin/main`'s `selectEncoderUIModes`.
constexpr deluge::ui::shell::Gestures kSelectEncoderGestures{
    deluge::ui::shell::Gesture::AffectEntireHeld, deluge::ui::shell::Gesture::NotesHeld,
    deluge::ui::shell::Gesture::Auditioning, deluge::ui::shell::Gesture::Stuttering};
} // namespace

using namespace deluge::site::literals;

using deluge::ui::gfx::Color;

namespace deluge::gui::ui {

using deluge::ui::shell::Scene;
using deluge::ui::shell::SceneRegistry;
using deluge::ui::shell::Services;
using deluge::ui::shell::ShellConfig;
using deluge::ui::shell::SurfaceRole;
using deluge::ui::widgets::core::EncoderRole;

ShellHostUI::ShellHostUI(ShellRuntime& runtime) : runtime_(runtime) {
	// Nothing of the runtime is touched here: both are static-init globals in different files, so the runtime may not
	// be built yet. Everything the guest reads of it is read later, through `shell()` and `surfaces()`.
}

// ---------------------------------------------------------------------------------------------
// Lifecycle
// ---------------------------------------------------------------------------------------------

bool ShellHostUI::opened() {
	runtime_.setGuest(this);
	// A pad held from an earlier visit was released to legacy once that visit closed; this visit starts with none.
	shell().lowering().forget_held_pads();
	// Nor any input an earlier visit was fed and closed before a tick routed: a turn just before a direct close is the
	// UI's that was current then, never this menu's.
	shell().discard_pending_input();
	// A visit is the editor's until its opener says otherwise (`markVisitWithoutEditor`).
	visitWithoutEditor_ = false;

	// Start from an empty stack rather than pushing onto whatever the last session left. This is
	// not tidiness: `SceneStack` holds one `Scene*` per kind, so pushing a kind that is already
	// stacked puts one object at two indices, and no lifecycle hook is coherent under that -- the
	// scene takes `on_enter` twice with no `on_exit` between and both indices share a single
	// `SceneState` slot (`SceneStack`'s one-scene-per-kind rule). Legacy's equivalent is
	// `SoundEditor::opened` calling `beginScreen()`, which
	// begins a menu session rather than resuming one. A root view whose body is a scene keeps it: the menu goes on top.
	clearToRoot();

	// **Seed the sticky-shift setting from flash, every time the guest opens.**
	//
	// The shell has its own shift state machine -- there is no seam to read legacy's through, see
	// the class's `@par Shift` -- and `InputLowering::toggle_shift` is a faithful port of
	// `Buttons::commandToggleShift` (`InputLowering::toggle_shift` against
	// `hid/buttons.cpp`) *except* that legacy reads the runtime feature at release time
	// while the shell reads a `LoweringConfig` field that defaults to false
	// (`ui/shell/input_lowering.h`). Left unseeded, a sticky-shift user's latched shift would be
	// invisible to `ctx.shift`, which is the whole gate on the menu's shortcut-pad jump
	// (`MenuPads::handle_pad`, `ui/scenes/menu/pads.cpp`) -- so shortcut pads would silently stop working under the
	// toggle.
	//
	// `opened()` is the right place and the setter is the right tool: `set_shift_is_sticky` exists
	// precisely because "the settings menu toggles it live" (`InputLowering::set_shift_is_sticky`), and this function
	// -- unlike the constructor, which runs at static-init before flash is read -- runs long after
	// `readSettingsFromFile`. The live half is mirrored in `ShiftIsSticky::writeCurrentValue`
	// (`origin/main:src/deluge/gui/menu_item/runtime_feature/shift_is_sticky.cpp`), which already had to pair with
	// `Buttons::clearShiftSticky()` for exactly the same reason; this seed is what covers a guest
	// opened after a setting changed while it was shut.
	shell().lowering().set_shift_is_sticky(runtimeFeatureSettings.get(RuntimeFeatureSettingType::ShiftIsSticky)
	                                       == RuntimeFeatureStateToggle::On);
	// And the SHIFT itself: one pressed before the guest opened -- SHIFT then a shortcut pad in a clip view -- is still
	// held, and the shell saw no press for it.
	shell().lowering().seed_shift(Buttons::isShiftButtonPressed(), Buttons::isShiftStuck(), nowMs());

	// **No `Shell::boot()` here, and its absence is deliberate.** The panels want a repaint on the way in,
	// and they get one without it: `SceneStack::reset` sets `changed_` unconditionally and a
	// successful `push` sets it too, and `Shell::tick` reacts to `changed_since_last_query()` by
	// requesting a repaint on **every** OLED surface, the grid and the widgets gate before it renders
	// anything -- which is the same three things `boot()` does. A call here would be redundant, and a
	// redundant repaint request reads as a load-bearing one. `displayOrLanguageChanged` does call
	// `boot()`, where there is no stack change to ride on.

	const size_t before = shell().stack().depth();
	shell().init(initial_);
	// `Shell::init` is `stack_.push(initial)` with the result dropped,
	// and `SceneStack::push` refuses an unregistered kind -- which is
	// exactly what a caller that never called `setInitialScene` gets, since a default `SceneId` is
	// `SceneKind::Null`. An empty guest is worse than no guest: it would swallow every pad
	// (`UI::padAction`'s `DEALT_WITH` default) while drawing nothing. So a refused push is a
	// refused open.
	if (shell().stack().depth() <= before) {
		return false;
	}

	// **Install the services, and re-seed everything they borrow from legacy.** They are the `App`'s
	// (`app/app.h`), installed into the shell this guest shows, over its `SceneStack` and `InputLowering`. Called here
	// as well as at boot because `currentSong` and `View`'s active mod controllable can both have moved since the last
	// open, and an unseeded `ModKnobs` does not merely do nothing: it declares every mod LED off and both knob
	// indicators at zero, on every tick the guest runs.
	//
	// **After the refusal check**, like the arm below and for a weaker version of the same reason:
	// a refused open is rolled back to the previous UI (`openGuest`), so there is no
	// guest to serve and re-seating slots on a shell nothing is about to tick is work with no
	// reader. The two lowering seeds above are deliberately not moved with it -- they are pure
	// writes to this object's own state and reading flash twice is cheaper than the reader having
	// to check where the boundary is.
	wireShellGuestServices();

	// **The first tick, and the only reason anything inside the guest ever runs.** Nothing above
	// armed a deadline: `Shell::init` is a bare `push` and `Shell::boot` calls `request_repaint()`,
	// which fires a gate without giving it a deadline, so
	// `Shell::next_wake()` is still `std::nullopt` here and there is nothing to convert. See
	// `armTickSoon`.
	//
	// **Only on the success path**, and that matters rather than being tidy: `openGuest` cancels the
	// shell's wake *before* calling this and on a refusal puts the open flag back. A wake asked for by a refused open
	// would therefore deliver this guest's `timerCallback` to the root instead -- the ui pass ticks the current host,
	// not whatever asked.

	armTickSoon();
	return true;
}

void ShellHostUI::focusRegained() {
	// The guest is current again (`openGuest`'s refusal rollback, with the guest already open), and
	// `Scene::on_resume` is the port of exactly that call, in as many words (`Scene::on_resume`).
	//
	// **`input_top()`, not `top()`**, and `on_resume`'s own contract is that it fires on the scene
	// *input reaches* again, which is why `SceneStack` fires it on `input_top()` and never on a
	// passive layer (`SceneStack`). Handing it to `top()` would give the resume to a
	// popup or a console line that never took input in the first place, and would skip the scene that genuinely gets
	// input back.
	shell().stack().input_top().on_resume();

	// **And ask again, because the wake was just cancelled.** `openGuest` cancels it before the open it rolls back.
	// Without this the guest would never tick again: frozen pads, a frozen panel, and input piling up in a queue only
	// `Shell::tick` drains.
	armTickSoon();
}

void ShellHostUI::displayOrLanguageChanged() {
	// The shell is retained-mode: a surface is re-rendered only when a gate asks for it
	// (`Shell::boot` is the one public way to ask for all of them). A language change
	// invalidates every string on screen without changing anything the shell watches, so without
	// this the guest would keep serving the frame it last rendered until something else happened.
	// `SoundEditor` overrides this hook too, for the same reason
	// (`readValueAgain`).
	//
	// **What this does not buy.** The repaint lands on the shell's next tick, whereas the base's
	// `renderUIsForOled()` makes legacy pull `renderOLED` before that -- so exactly one frame of the
	// old language can still go out. Chaining to the base keeps that pull, because the alternative
	// is legacy never being told the panel is stale at all.
	shell().boot();
	// `boot()` requests repaints without arming any deadline, so
	// `compute_next_wake` has nothing to report and the "next tick" above would be whatever tick
	// happened to come along. On an idle guest that is never. Hence the explicit ask.
	armTickSoon();
	::UI::displayOrLanguageChanged();
}

// ---------------------------------------------------------------------------------------------
// Composition queries
// ---------------------------------------------------------------------------------------------

bool ShellHostUI::canSeeViewUnderneath() {
	// **Not `oled_transparent(Main)`.** Pairing this hook with the scene's OLED transparency would be
	// wrong, and the shipped tree contradicts it twice over:
	//
	//  - Legacy's OLED transparency is a *data member*, `UI::oledShowsUIUnderneath`
	//    (`gui/ui/ui.h`), set false by `UI::UI` and read by
	//    `doAnyPendingOLEDRendering` to decide how far down the stack to start drawing. `SoundEditor` leaves it false
	//    and `MenuScene::oled_transparent` returns false (`ui/scenes/menu/menu_scene.h`) -- those two already agree,
	//    and neither is this hook.
	//  - `Slicer` sets `oledShowsUIUnderneath = true` and returns **false** here
	//    (`origin/main:src/deluge/gui/ui/slicer.h`), on the same object. One legacy UI holding both values at once is
	//    proof the two questions are independent.
	//
	// What this hook actually gates is whether the *root view* is still live underneath:
	// `UI::graphicsRoutine` runs the root's per-frame animation only when it is true
	// (`gui/ui/ui.cpp`), and `Session::armingChanged` re-arms the play flash and the OLED
	// dirty bit through it. The shell's
	// question of the same shape is `Scene::occludes_grid` -- "does this scene cover the grid
	// completely, so scenes beneath need not render?" -- so this is its
	// negation.
	//
	// It lands where legacy lands for the first tenant: `SoundEditor::canSeeViewUnderneath` is true
	// (`origin/main:src/deluge/gui/ui/sound_editor.h`) and `MenuScene::occludes_grid` is false
	// (`ui/scenes/menu/menu_scene.h`). Mapping it to `oled_transparent(Main)` would have made
	// it false and frozen the clip view's playhead under an open menu.
	// A scene over the view that legacy has as a plain `UI` (`canSeeViewUnderneath` false) stops the root's
	// animation while it has the input: the recorder, the song browsers.
	if (shell().stack().has_input_scene() && shell().stack().input_top().stops_root_animation()) {
		return false;
	}
	return !shell().stack().top().occludes_grid();
}

void ShellHostUI::refreshRootFacts() {
	refreshShellRootFacts();
}

// ---------------------------------------------------------------------------------------------
// Rendering
// ---------------------------------------------------------------------------------------------

void ShellHostUI::renderOLED(deluge::hid::display::oled_canvas::Canvas& /*canvas*/) {
	// The shell sends its own frames.
}

// ---------------------------------------------------------------------------------------------
// The tick
//
// The whole of the guest's clock, in three functions. `timerCallback` is the only place
// `Shell::tick` is called from, so it is the only place any of the shell runs at all -- routing,
// rendering, LEDs and the wake computation are all steps of that one function
// (`Shell::tick`). Everything else in this file either feeds a queue or answers a
// legacy query.
// ---------------------------------------------------------------------------------------------

ActionResult ShellHostUI::timerCallback() {
	const uint32_t now = nowMs();

	// The screensaver's legacy-side inhibitors (`Screensaver::timerEvent` in `hid/display/screensaver.cpp`); the
	// working animation is the shell's own scene.
	tickShell(now);

	// The menu's transition record, the automation view's half of the wall: filed by `after_render`, so drained after
	// the tick, and above the close check, which returns, so the closing tick's record is not left behind.
	dispatchMenuTransitions();

	// The browser host's poll: the answers this tick's requests left held, the `.syx` read, the preview's load and the
	// browser's scroll. After the tick, because the answers were produced inside it; above the close check, so the
	// closing tick's answers are delivered; unconditional, because nothing announces any of them.
	deluge::ports::pollShellBrowserHost();

	// The slicer's loads -- the open a SLICE asked for above, an audition, a slice -- advance on the guest's ticks, as
	// the legacy slicer's do on its `graphicsRoutine`; `rearmTimer` keeps those ticks coming while one is out.
	pollShellSlicer();

	// A drum creator's browser or take that refused: legacy opens its editor in their place, whose exit ends the UI
	// mode, so this visit's close must too. Read before the close check below, which may close on this tick.
	if (visitWithoutEditor_ && deluge::ports::shellVisitFellBackToEditor()) {
		visitWithoutEditor_ = false;
	}

	// What the audio tier reads to decide whether the sample preview sounds, after this tick moved the stack.
	refreshShellSamplePreviewSounds();
	refreshShellRangeDisplay(); // the root's range highlight follows the picker
	refreshShellDxColumn();     // the keyboard's DX column flashes the edited operator

	// **The short-Back exit, which is the only exit a user actually performs.**
	//
	// The long press is the shell's (`Shell::leave_on_held_back`). A short Back is fed into the shell like any other
	// button (`buttonAction` below) and routed inside
	// `Shell::tick`, where `MenuScene` answers Back at depth 0 with `Action::Kind::Remove{.pop_to = FirstApp}`
	// (`MenuScene::handle_event`'s Back arm, `ui/scenes/menu/menu_scene.cpp`), the port of
	// `origin/main:src/deluge/gui/ui/sound_editor.cpp`'s BACK case -> `goUpOneLevel()` -> `SoundEditor::goUpOneLevel`,
	// whose depth-0 arm is `exitCompletely()`. That removes the scene and empties the stack, and **nothing in legacy
	// closes this UI when it happens**: `close()` lived only on `exitUI`'s path.
	//
	// What that left is precisely the state `opened()` refuses to create -- "An empty guest is worse
	// than no guest: it would swallow every pad while drawing nothing" (`ShellHostUI::opened`).
	// Back from the menu's root left `shellHostUI` current with an empty stack, `renderOLED` painting nothing
	// over legacy's cleared frame, and every later button (Session, Select) swallowed. So the close belongs on both
	// paths, and this is the one that carries the short press.
	//
	// **After the tick, not before**: the tick is what routes the Back and applies the `Remove`
	// (`Shell::tick`), so the stack cannot be seen empty until it has run. And **before
	// `rearmTimer`**, which is skipped entirely on this path for the same reason `exitUI`'s close
	// asks for nothing: `guestClosed` cancels the wake itself before handing focus to the root, so an ask here would
	// either be undone one line later or deliver this guest's `timerCallback` to the root (the ui pass ticks the
	// current host).
	// Nothing left that takes input -- an empty stack, or only passive overlays (a knob popup, a console line) -- is a
	// guest with nothing to offer: it closes, and `closeGuest` hands a showing knob popup to legacy and leaves the
	// notices' scenes to the root.
	if (!shell().stack().has_input_scene_above_root()) {
		closeGuest();
		return ActionResult::DEALT_WITH;
	}

	// The drains above handed scenes their answers after `Shell::tick` computed its wake (a preview settling changes
	// the browser's pads, and its timer asks for the repaint).
	shell().reconsider_wake(now);

	// Unconditional here, but **not unconditional inside**: `rearmTimer` refuses when this guest is
	// no longer the current host. The argument is at `rearmTimer` itself.
	rearmTimer(now);

	// `DEALT_WITH` is inert
	// here: nothing in that arm reads any other value.
	return ActionResult::DEALT_WITH;
}

void ShellHostUI::rearmTimer(uint32_t now) {
	// **Only while this guest is the current host.** The runtime's `rearm` holds the guard; this is why the guest
	// needs it.
	//
	// The wake is not this object's. It is *the current host's*: the ui pass runs the current host's
	// `timerCallback()`, never whatever asked. Asking while something else is current does not delay this guest's
	// tick, it **delivers this guest's tick to a stranger**. `opened()` guards that hazard for a refused open, and
	// `timerCallback`'s close check for the short-Back exit; this guard is defence in depth for the next path.
	//
	// The guard is in the re-arm rather than at the one call site because arming a timer that will be
	// delivered elsewhere violates the re-arm's contract, not its caller's -- and because the re-arm's
	// nothing-armed branch arms a second time for the SD poll, which a call-site guard
	// would leave uncovered on the day someone adds a third. `armTickSoon` is mostly unguarded by
	// design: of its fourteen call sites, ten -- the other input hooks, `opened()`,
	// `displayOrLanguageChanged()` and `exitUI()` -- are on which the guest is current by
	// construction, and `focusRegained`'s is the one arm that MUST fire while this guard is
	// suppressing, so guarding it too would be the wedge this one avoids. **The eleventh is not**:
	// `padAction`'s forward branch runs a legacy view's pad handler, which may open a UI over the guest -- so that
	// one site carries its own `isOpen()` guard rather than relying on this
	// precondition; see the comment there. Nor are the three note-mode forwards in
	// `buttonAction`, `horizontalEncoderAction` and `verticalEncoderAction`, which call legacy
	// handlers from inside this guest's hooks in the same way, and carry the same guard.
	runtime_.rearm(now, this);
}

void ShellHostUI::wakeForPendingFacts() {
	// A notice left for this guest's shell (`drain_notifications` skips the queue while it is current) wakes it too,
	// and so does an engine's outcome, which its presenters turn into notices on that tick.
	if (isOpen()
	    && (deluge::base::notify::dirty().pending(deluge::base::notify::DirtyConsumer::Shell)
	        || deluge::base::notify::notices().size() != 0 || deluge::base::notify::outcomes().size() != 0)) {
		armTickSoon();
	}
}

void ShellHostUI::armTickSoon() {
	// While an offline stem export waits on the card, the sample clock the UI timers run on hardly moves, so an armed
	// tick would wait for the export: the cancel window would not draw, nor take its OK. The guest ticks at once
	// instead, as legacy's UIs act inside their own handlers.
	if (stemExportRendersOffline() && isOpen() && !runtime_.ticking()) {
		(void)timerCallback();
		return;
	}
	ShellRuntime::armTickSoon();
}

// ---------------------------------------------------------------------------------------------
// Input
//
// Every hook here does the same three things in the same order: take or release the shell's
// SD-routine lock, feed the event, and return the value legacy's own dispatcher wants. Nothing
// asks the shell what happened, because nothing can -- routing runs in `Shell::pump_input`, which
// only `Shell::tick` calls (`Shell::pump_input`).
//
// **Input is never deferred.** No card routine runs re-entrantly under an input handler, so the
// shell's `InputLowering::set_sd_busy` lock is never taken and every event is fed as it arrives.
// ---------------------------------------------------------------------------------------------

uint32_t ShellHostUI::nowMs() const {
	return runtime_.nowMs();
}

std::optional<ActionResult> ShellHostUI::forwardRootScroll(bool horizontal, int32_t offset) {
	// The input top passes the scroll to the root scene (`Scene::passes_scroll_to_root`), which takes it alone.
	if (!shell().stack().has_input_scene() || !shell().stack().input_top().passes_scroll_to_root()) {
		return std::nullopt;
	}
	(void)shell().route_to_root(
	    deluge::ui::shell::UiEvent{.kind = deluge::ui::shell::UiEvent::Kind::Encoder,
		                           .encoder = horizontal ? EncoderRole::Horizontal : EncoderRole::Vertical,
		                           .delta = static_cast<int8_t>(std::clamp<int32_t>(offset, -127, 127))},
	    nowMs());
	return ActionResult::DEALT_WITH;
}

deluge::ui::shell::HostForwards::Taken ShellHostUI::takeForwarded(const deluge::ui::shell::UiEvent& event,
                                                                  uint32_t now) {
	using deluge::ui::shell::ButtonId;
	using deluge::ui::shell::UiEvent;
	using Taken = deluge::ui::shell::HostForwards::Taken;
	if (!isOpen()) {
		return Taken::No;
	}
	// A button arm's answer, as legacy's tail read it: dealt with, or the tail's to finish.
	const auto answered = [](ActionResult result) {
		return result == ActionResult::DEALT_WITH ? Taken::Yes : Taken::TailOnly;
	};
	const auto either = [](bool took) { return took ? Taken::Yes : Taken::No; };
	const Taken taken = [&]() -> Taken {
		const bool gold_push = (event.kind == UiEvent::Kind::Button || event.kind == UiEvent::Kind::EncoderButton)
		                       && (event.button == ButtonId::ModEnc0 || event.button == ButtonId::ModEnc1);
		if (gold_push) {
			if (!automationEditorTakesKnobs()) {
				return Taken::No;
			}
			forwardAutomationGoldPush(event.button == ButtonId::ModEnc0 ? 0 : 1, event.on);
			return Taken::Yes;
		}
		switch (event.kind) {
		// The encoders' pushes (X and Y, SELECT, the tempo encoder's) are buttons to the forwards, as to legacy.
		case UiEvent::Kind::Button:
		case UiEvent::Kind::EncoderButton: {
			const std::optional<deluge::hid::Button> b = hidButtonOf(event.button);
			if (!b) {
				return Taken::No;
			}
			for (const auto forward :
			     {&forwardAutomationButton, &forwardMenuSaveButton, &forwardMenuViewButton, &forwardMenuAffectEntire}) {
				if (const std::optional<ActionResult> result = forward(*b, event.on)) {
					return answered(*result);
				}
			}
			// Fed to the scene, and the transport's tail kept off it: RECORD a browser or the recorder takes, PLAY the
			// pattern browser takes.
			if ((*b == deluge::hid::button::RECORD && (browserTakesRecord() || recorderTakesRecord(event.on)))
			    || (*b == deluge::hid::button::PLAY && patternBrowserTakesPlay())) {
				return Taken::SceneOnly;
			}
			// The recorder's fill release: fed to the scene, then the root view's.
			if (recorderPassesFillRelease(*b, event.on)) {
				return rootViewButtonAction(*b, event.on) == ActionResult::DEALT_WITH ? Taken::SceneOnly : Taken::No;
			}
			return Taken::No;
		}
		case UiEvent::Kind::Encoder:
			switch (event.encoder) {
			case EncoderRole::GoldLower:
			case EncoderRole::GoldUpper:
				if (!automationEditorTakesKnobs()) {
					return Taken::No;
				}
				forwardAutomationGoldTurn(event.encoder == EncoderRole::GoldLower ? 0 : 1, event.delta);
				return Taken::Yes;
			case EncoderRole::Horizontal:
				return either(forwardMenuHorizontal(event.delta, now).has_value()
				              || forwardRootScroll(true, event.delta).has_value());
			case EncoderRole::Vertical:
				return either(forwardMenuVertical(event.delta).has_value()
				              || forwardRootScroll(false, event.delta).has_value()
				              || forwardMarkerVertical(event.delta).has_value()
				              || forwardBrowserVertical(event.delta).has_value());
			case EncoderRole::Select: {
				if (forwardAutomationSelectTurn(event.delta)) {
					return Taken::Yes;
				}
				// `selectEncoderAction`'s gate: the menu edits only in the UI modes it lists, and not in learn mode.
				const deluge::ui::shell::Scene& top = shell().stack().input_top();
				return either(top.kind() == deluge::ui::scenes::menu::kMenuSceneKind
				              && (!deluge::ports::view::held_within(kSelectEncoderGestures) || engine_mode_active()
				                  || menuLearnMode()));
			}
			default:
				return Taken::No;
			}
		default:
			return Taken::No;
		}
	}();
	if (taken != Taken::No && isOpen()) {
		armTickSoon();
	}
	return taken;
}

std::optional<deluge::hid::Button> ShellHostUI::hidButtonOf(deluge::ui::shell::ButtonId id) const {
	const deluge::ui::shell::BoardProfile& p = runtime_.shell().lowering().profile();
	for (size_t i = 0; i < p.button_by_matrix.size(); ++i) {
		if (p.button_by_matrix[i] == id && id != deluge::ui::shell::ButtonId::None) {
			return deluge::hid::button::fromXY(static_cast<int32_t>(i % p.button_cols),
			                                   static_cast<int32_t>(i / p.button_cols));
		}
	}
	return std::nullopt;
}

// ---------------------------------------------------------------------------------------------
// Leaving
// ---------------------------------------------------------------------------------------------

void ShellHostUI::tickShell(uint32_t now) {
	runtime_.tick(now, this);
}

void ShellHostUI::uisTakenDown() {
	// Never from inside the guest's tick, which would have its stack reset under it.
	deluge::contract::check(!runtime_.ticking(), "SHT1"_f);
	// At once: both takers-down (`LoadSongUI`'s load job and `ClearSong`'s accept) run outside the guest's tick, and
	// a guest no longer open is never ticked again to do it later.
	//
	// The slicer's held audition names a row of the outgoing song's kit, and the drum creator's drum is in it: both are
	// dropped whether the guest is up or not (a close has already dropped them). A slice out cannot be dropped, which
	// is why a MIDI next-song waits for it (`PlaybackHandler::tryGlobalMIDICommands`).
	releaseShellSlicerBeforeClose();
	forgetShellDrumCreator();
	// The menu's context outlives the guest (its close paths read the root), so it names the outgoing song whether the
	// guest is up or not; and the services a root view's shell ticks read it too.
	forgetMenuContext();
	forgetShellServicesSong();
	deluge::ports::forgetRootViewOpens();
	if (!isOpen()) {
		// A root view's scene names the outgoing song too, guest or not; the root view that follows opens its own.
		if (runtime_.rootHost() != nullptr) {
			shell().stack().reset();
		}
		return;
	}
	// The recorder's take ends with no `ClearWorking`: the legacy display, which shows notices once the guest is gone,
	// would take the taker-down's own animation down with it. The shell's animation goes here instead.
	endShellRecorderTakeForTeardown();
	// Everything, a root scene too: it names the outgoing song, and the root view that follows opens its own.
	shell().stack().reset();
	// As at the close: what the exits asked of the browser host is answered now.
	deluge::ports::deliverShellBrowserAnswers();
	shell().notices().disarm_working();
	shell().discard_pending_input();
	visitWithoutEditor_ = false;
	refreshShellSamplePreviewSounds();
}

void ShellHostUI::flushPendingInput() {
	if (flushing_ || !shell().input_pending()) {
		return;
	}
	flushing_ = true;
	tickShell(nowMs());
	flushing_ = false;
}

ActionResult ShellHostUI::exitUI() {
	// **What this hook is in legacy.** Chiefly the long-press-Back exit, which the shell now runs itself
	// (`Shell::leave_on_held_back`). `SoundEditor::exitUI` is `exitCompletely()`
	// (`origin/main:src/deluge/gui/ui/sound_editor.h`), which leaves the whole menu however deep it was, not one
	// level of it.
	//
	// **A UI that exits closes itself; it does not return `NOT_DEALT_WITH` for `closeUI` to act on.**
	// Neither caller does that, and every legacy implementation closes *itself*. `RenameUI::exitUI` is `close(); return
	// ACTIONED_AND_CAUSED_CHANGE;`
	// (`origin/main:src/deluge/gui/ui/rename/rename_ui.cpp`), `SampleMarkerEditor::exitUI` is the same two lines
	// (`origin/main:src/deluge/gui/ui/sample_marker_editor.cpp`), `Browser::exitUI` is `exitAction()` and the same
	// value (`origin/main:src/deluge/gui/ui/browser/browser.h`), and `exitCompletely` calls `close()`. A guest that
	// only returned a value would trap the user inside itself, because nothing on the other end acts on it.
	//
	// @par The two readers of the return value, measured
	//
	// `grep -rn "exitUI" src/ | grep -v exitUIMode` is 26 lines; two of them read what comes back,
	// and they read it for different values:
	//
	//   * `gui/ui_timer_manager.cpp` stores it. There is no `closeUI` in that path.
	//   * the keyboard columns' host (`KeyboardColumns::exit_overlay`, `deluge/ports/keyboard_columns.cpp`) tests for
	//     `ACTIONED_AND_CAUSED_CHANGE`, and on it the scene's sidebar kills its top-left key -- the keyboard sidebar's
	//     menu-exit pad, behind `RuntimeFeatureSettingType::EnableKeyboardViewSidebarMenuExit`.
	//
	// **The close path answers `ACTIONED_AND_CAUSED_CHANGE`, and the reason is not the keyboard
	// reader above.** Routing pads into the *shell* does not put a pad anywhere near
	// `KeyboardScreen`: `MatrixDriver::padAction` calls `getCurrentUI()->padAction` and nothing else,
	// so while the guest is open the only way `ColumnControlsKeyboard::evaluatePads` runs at all is
	// if the current UI hands the pad on -- which is precisely what `SoundEditor::padAction` does
	// when the keyboard screen is the root and what this guest does **not** do. `evaluatePads` has
	// **one route in**, not one caller: `grep -rn evaluatePads src/deluge` gives six call sites, of
	// which five are subclasses chaining up to `ColumnControlsKeyboard::evaluatePads` (the layouts
	// under `origin/main:src/deluge/gui/ui/keyboard/layout/`) and only `KeyboardScreen` enters from outside the
	// hierarchy. So that reader stays unreachable under the guest.
	//
	// The value is what it is for the reasons that do hold:
	//
	//   * `ui.h`'s own contract for this hook is "returns whether a UI exited" (`UI::exitUI`).
	//     On the close path a UI did exit, so `NOT_DEALT_WITH` would be the wrong answer to the
	//     question asked, however honest it is about the press.
	//   * Every legacy implementation that closes itself answers `ACTIONED_AND_CAUSED_CHANGE`,
	//     including the tenant this guest stands in for: `SoundEditor::exitUI` is `exitCompletely()`
	//     (`origin/main:src/deluge/gui/ui/sound_editor.h`), whose last line is that value. The guest
	//     does what `SoundEditor` does.
	//   * It is provably safe: the two readers above are the only ones, one tests a different
	//     value and the other cannot run.
	//
	// **The pop depth is not a divergence.** Legacy's long-press Back leaves the *whole* menu
	// however deep it was, not one level. So does this, for the first tenant: the menu keeps
	// its navigation depth inside one scene (`MenuScene`'s `st_.depth`) and only asks the shell to
	// remove itself when Back arrives at depth 0 (`MenuScene::handle_event`'s Back arm). One `pop()`
	// here is therefore one whole menu, exactly as `exitCompletely` is. A future tenant that stacks a
	// scene per level would make this differ, and that is the condition to watch.
	//
	// **Leaving the *settings* menu persists settings.** It is what writes `FlashStorage`, the MIDI
	// devices file, the runtime-feature settings and the MIDI-follow defaults, and `closeGuest` does
	// that through `saveSettingsBeforeClose`, which keys on the menu's root rather than on
	// the stack (the guest itself cannot know it is in a settings root).
	//
	// Both directions of the contract, spelled out:
	//
	//  - **A scene that takes input is still stacked after the exit** -- something inside the guest
	//    took it. `DEALT_WITH`, and the guest stays open. Returning `NOT_DEALT_WITH` here would be a
	//    lie about a press that was consumed, and closing here would pop the guest a level early.
	//  - **None is** -- the stack is empty or holds only passive overlays (a knob popup, a console
	//    line): the guest has nothing left to offer and is itself what Back leaves. `closeGuest()`
	//    hands a showing knob popup to legacy, leaves the notices' scenes to the root and closes, then
	//    `ACTIONED_AND_CAUSED_CHANGE`.
	//
	// What Back leaves is the input top, not the raw top: a passive overlay drawn over it is not
	// the scene the user is in.
	// A slice that is out lands in the kit it was asked for, so the guest stays until it has: as the slicer refuses
	// a short Back while it commits.
	if (shellSliceOut()) {
		return ActionResult::DEALT_WITH;
	}
	// A turn or press fed since the last tick is the scene's that is up now, as legacy gives it to the current UI at
	// once; a BACK among them may leave nothing for this exit to remove.
	flushPendingInput();
	// No context menu overrides `exitUI` in main: `UI::exitUI` does nothing, so a long BACK leaves the menu up.
	if (shell().stack().has_input_scene()
	    && shell().stack().input_top().kind() == deluge::ui::scenes::context_menu::kContextMenuSceneKind) {
		return ActionResult::DEALT_WITH;
	}
	if (shell().stack().has_input_scene_above_root()) {
		(void)shell().stack().remove(shell().stack().input_top().kind());
	}
	if (shell().stack().has_input_scene_above_root()) {
		// The stack moved, so the next tick will re-render everything (`SceneStack::pop` sets
		// `changed_`, which `Shell::tick` turns into a repaint request
		// on every gate) -- but nothing schedules that tick. This hook is
		// reached from outside a tick, so whatever wake the guest last asked for is still standing and
		// may be a long way off.
		armTickSoon();
		return ActionResult::DEALT_WITH;
	}
	closeGuest();
	return ActionResult::ACTIONED_AND_CAUSED_CHANGE;
}

bool ShellHostUI::rootKeepsPopups() {
	const std::span<deluge::ui::shell::Scene* const> scenes = shell().stack().scenes();
	return runtime_.rootHost() != nullptr && !scenes.empty() && scenes[0]->is_root();
}

void ShellHostUI::clearToRoot() {
	const std::span<deluge::ui::shell::Scene* const> scenes = shell().stack().scenes();
	if (rootKeepsPopups()) {
		// The notices' scenes and the knob popup stay over the root, which shows them now: a popup outlives the UI
		// that raised it, as main's one display keeps it.
		std::array<deluge::ui::shell::SceneKind, deluge::ui::shell::kStackDepth> guest{};
		size_t count = 0;
		for (size_t i = 1; i < scenes.size(); ++i) {
			if (!deluge::ui::shell::is_notice_scene(scenes[i]->kind()) && !scenes[i]->in_popup_slot()) {
				guest[count++] = scenes[i]->kind();
			}
		}
		for (size_t i = count; i-- > 0;) {
			(void)shell().stack().remove(guest[i]);
		}
		runtime_.drawNoticePopupsFor(runtime_.rootHost());
		return;
	}
	shell().stack().reset();
}

void ShellHostUI::closeGuest() {
	// Input fed since the last tick reaches the closing scenes first; whatever is left after is dropped below. A
	// setting the flush's turn wrote has applied whole by the time the settings are saved, its setter having called the
	// host; an action a press in it filed is performed in it, as main performed a press before whatever closed the
	// menu.
	flushPendingInput();
	// This function is the body of both of the guest's own close paths -- `exitUI`'s long-press Back and
	// `timerCallback`'s close once nothing stacked takes input.
	// `SoundEditor::exitCompletely`'s note arms are the menu's own, run as it leaves the stack (`MenuScene::on_exit`):
	// before this close, so before the root view's `focusRegained` reads the note selection. Its settings arm:
	// A visit with no editor open (a song menu, the browser or recorder a view opened) closes as main's UIs do there,
	// saving nothing; the settings menu's close saves.
	if (!visitWithoutEditor_) {
		saveSettingsBeforeClose();
	}
	// A drum the creator made and the browser was backed out of: `SampleBrowser::exitAction` deletes it before closing.
	discardShellDrumCreatorBeforeClose();
	releaseShellSlicerBeforeClose();

	// The guest's own state goes, and a knob popup the root does not keep is handed off; then the guest's scenes go so
	// the next open starts clean.
	if (closeHook_ != nullptr) {
		closeHook_(nowMs(), rootKeepsPopups());
	}
	clearToRoot();
	// The exits just run may have asked the browser host for something (the sample browser stops its preview), and the
	// answer it held would otherwise wait for a tick this guest no longer has.
	deluge::ports::deliverShellBrowserAnswers();
	// Anything still pending after the flush was for the scenes just emptied.
	shell().discard_pending_input();
	refreshShellSamplePreviewSounds(); // the emptied stack: no preview sounds when the guest next opens

	// No ask on the close path: `guestClosed` cancels the wake itself before handing focus to the root. Asking here
	// would either be undone one line later or, worse, deliver this guest's `timerCallback` to the root -- the ui pass
	// ticks the current host.
	deluge::gui::ui::guestClosed(*this);

	// `exitCompletely`'s last statement, after its `close()`: the audition the note-row editor keeps ends with the menu
	// (a held AFFECT ENTIRE ends in the menu's own exit). A visit `main` runs with no editor open
	// (`markVisitWithoutEditor`) ends as `main`'s browser's and recorder's exits do, the audition untouched.
	if (!std::exchange(visitWithoutEditor_, false)) {
		// The audition pads still held stay held, out of the audition mode: a main pad then edits notes again.
		deluge::ports::note_edit::leave_audition_mode();
	}
}

// -- MIDI learn ---------------------------------------------------------------------
//
// See `@par MIDI learn` on the class. Each offer goes to the guest's chain -- the input-top scene, then the song view's
// learn -- and, when nothing there uses it, to the base answer, which is legacy's own learn mode reaching `View`.

} // namespace deluge::gui::ui

// SDRAM: the guest is menu-time state, never read by the audio tier or an interrupt. Its shell is the runtime's.
PLACE_SDRAM_BSS deluge::gui::ui::ShellHostUI shellHostUI{deluge::gui::ui::shellRuntime()};

namespace deluge::gui::ui {
namespace {
/// @brief `ShellHostUI::takeForwarded`, as the shell asks it.
class GuestForwards final : public deluge::ui::shell::HostForwards {
public:
	Taken take(const deluge::ui::shell::UiEvent& event, uint32_t now_ms) override {
		return shellHostUI.takeForwarded(event, now_ms);
	}
	void root_may_have_moved() override {
		if (shellHostUI.isOpen()) {
			shellHostUI.refreshRootFacts();
		}
	}
};
} // namespace

deluge::ui::shell::HostForwards& guestForwards() {
	PLACE_SDRAM_DATA static GuestForwards forwards; // its vtable pointer is a non-zero initial value
	return forwards;
}
} // namespace deluge::gui::ui
