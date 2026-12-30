#include "app/guest.h"

#include "app/hosts.h"
#include "app/ui_host.h"
#include "base/notify/dirty_set.h"
#include "base/notify/notice_queue.h"
#include "base/notify/outcome.h"
#include "board_config.h" // PLACE_SDRAM_BSS, PLACE_SDRAM_DATA
#include "definitions_cxx.hpp"
#include "model/settings/runtime_feature_settings.h"
#include "ports/browser_host.h"
#include "ports/legacy_ui_modes.h"
#include "ports/note_edit_seam.h"
#include "ports/root_views.h"
#include "ports/shell_action_dispatch.h"
#include "ports/shell_automation_glue.h"
#include "ports/shell_drum_creator.h"
#include "ports/shell_guest_services.h"
#include "ports/shell_slice_ops.h"
#include "ports/view.h"
#include "ui/scenes/context_menu/context_menu_scene.h"
#include "ui/scenes/menu/menu_scene.h"
#include "ui/shell/gesture.h"
#include "ui/shell/host_forwards.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"
#include "ui/shell/shell.h"
#include "ui/widgets/core/input.h"
#include "util/shell_slice_out.h"

import std.compat;

import deluge.base.contract;

using namespace deluge::site::literals;

namespace deluge::app {

namespace {

/// What the menu edits with held under a select turn: `origin/main`'s `selectEncoderUIModes`.
constexpr deluge::ui::shell::Gestures kSelectEncoderGestures{
    deluge::ui::shell::Gesture::AffectEntireHeld, deluge::ui::shell::Gesture::NotesHeld,
    deluge::ui::shell::Gesture::Auditioning, deluge::ui::shell::Gesture::Stuttering};

Guest::CloseHook& close_hook_slot() {
	PLACE_SDRAM_BSS static Guest::CloseHook hook = nullptr;
	return hook;
}

} // namespace

Guest::Guest(UiHost& host) : host_(host) {
}

void Guest::set_close_hook(CloseHook hook) {
	close_hook_slot() = hook;
}

Guest::CloseHook Guest::close_hook() {
	return close_hook_slot();
}

bool Guest::opened() {
	host_.set_guest(this);
	// Nothing an earlier visit held or was fed carries into this one: a pad held then was released as it closed, and
	// a turn just before a direct close was the scene's that was current then.
	shell().lowering().forget_held_pads();
	shell().discard_pending_input();
	visit_without_editor_ = false;

	// From the root, not onto whatever the last visit left: the stack holds one `Scene*` per kind, so pushing a kind
	// already stacked would put one object at two places, entered twice with one state slot. A root scene stays and
	// the guest's scene goes on top. The repaint on the way in needs no `Shell::boot()`: the stack's change asks
	// `Shell::tick` to repaint every surface.
	clear_to_root();

	// The sticky-shift setting, read from flash each open: the settings menu sets it live, and this covers one read
	// from flash after boot. Adopted, not set: setting it off drops the shift, and a SHIFT held over the root view as a
	// shortcut pad opens the guest is still held, the gate on the menu's own shortcut jumps.
	shell().lowering().adopt_shift_is_sticky(runtimeFeatureSettings.get(RuntimeFeatureSettingType::ShiftIsSticky)
	                                         == RuntimeFeatureStateToggle::On);

	// `Shell::init` pushes the initial scene and drops the answer, and the stack refuses an unregistered kind (the
	// default `SceneKind::Null` among them). An empty guest would take every pad and draw nothing, so a refused push
	// is a refused open.
	const size_t before = shell().stack().depth();
	shell().init(initial_);
	if (shell().stack().depth() <= before) {
		return false;
	}

	// The services, re-seeded: the song and the knobs' focus may have moved since the last open, and an unseeded
	// `ModKnobs` would declare every mod LED off and both knob indicators at zero. After the refusal check: a refused
	// open serves nothing.
	deluge::gui::ui::wireShellGuestServices();

	// The first tick, and the only reason anything inside the guest runs: nothing above armed a deadline. Only on
	// success: `deluge::app::open_guest` cancelled the wake before this, and a wake a refused open asked for would tick
	// the root.
	arm_tick_soon();
	return true;
}

void Guest::set_open(bool open) {
	open_.store(open, std::memory_order_relaxed);
	if (!open) {
		deluge::gui::ui::clearShellSamplePreviewSounds();
	}
}

void Guest::focus_regained() {
	// The scene input reaches again resumes (`SceneStack` resumes `input_top()`, never a passive layer).
	shell().stack().input_top().on_resume();
	// `deluge::app::open_guest` cancelled the wake before the open it rolls back: without a new one the guest never
	// ticks again.
	arm_tick_soon();
}

void Guest::refresh_root_facts() {
	deluge::gui::ui::refreshShellRootFacts();
}

void Guest::tick() {
	const uint32_t now = host_.now_ms();
	tick_shell(now);

	// What the scenes asked of the host during the tick, drained after it and above the close below, so the closing
	// tick's are not left behind: the menu's transitions, the browser host's held answers and its reads, the slicer's
	// loads (`rearm` keeps the ticks coming while one is out).
	deluge::gui::ui::dispatchMenuTransitions();
	deluge::ports::pollShellBrowserHost();
	deluge::gui::ui::pollShellSlicer();

	// A drum creator's browser or take that refused opens the editor in its place, whose close ends the audition as
	// an editor's does. Read before the close below, which may close on this tick.
	if (visit_without_editor_ && deluge::ports::shellVisitFellBackToEditor()) {
		visit_without_editor_ = false;
	}

	deluge::gui::ui::refreshShellSamplePreviewSounds(); // the audio tier's preview gate, after the stack moved
	deluge::gui::ui::refreshShellRangeDisplay();        // the root's range highlight follows the picker
	deluge::gui::ui::refreshShellDxColumn();            // the keyboard's DX column flashes the edited operator

	// Nothing left that takes input (an empty stack, or only passive overlays: a knob popup, a console line) is a guest
	// with nothing to offer, which is what a short BACK at the menu's root leaves: the menu removes itself and nothing
	// else closes the guest. After the tick, which routes the BACK; and no rearm, since `deluge::app::guest_closed`
	// cancels the wake and a wake asked here would tick the root.
	if (!shell().stack().has_input_scene_above_root()) {
		close();
		return;
	}

	// The drains above handed scenes their answers after `Shell::tick` computed its wake (a preview settling changes
	// the browser's pads, and its timer asks for the repaint).
	shell().reconsider_wake(now);
	host_.rearm(now, Host::Guest);
}

void Guest::wake_for_pending_facts() {
	if (is_open()
	    && (deluge::base::notify::dirty().pending(deluge::base::notify::DirtyConsumer::Shell)
	        || deluge::base::notify::notices().size() != 0 || deluge::base::notify::outcomes().size() != 0)) {
		arm_tick_soon();
	}
}

void Guest::arm_tick_soon() {
	if (deluge::gui::ui::stemExportRendersOffline() && is_open() && !host_.ticking()) {
		tick();
		return;
	}
	deluge::app::arm_tick_soon();
}

bool Guest::forward_root_scroll(bool horizontal, int32_t offset) {
	if (!shell().stack().has_input_scene() || !shell().stack().input_top().passes_scroll_to_root()) {
		return false;
	}
	(void)shell().route_to_root(
	    deluge::ui::shell::UiEvent{.kind = deluge::ui::shell::UiEvent::Kind::Encoder,
		                           .encoder = horizontal ? deluge::ui::widgets::core::EncoderRole::Horizontal
		                                                 : deluge::ui::widgets::core::EncoderRole::Vertical,
		                           .delta = static_cast<int8_t>(std::clamp<int32_t>(offset, -127, 127))},
	    host_.now_ms());
	return true;
}

namespace {

using Taken = deluge::ui::shell::HostForwards::Taken;

/// @brief A button's (or an encoder's push's) arms: the automation editor's, the menu's SAVE, the views and AFFECT
///        ENTIRE, then the transport's tail kept off what a scene takes.
Taken take_button(deluge::ui::shell::ButtonId b, bool on) {
	using deluge::ui::shell::ButtonId;
	namespace gui = deluge::gui::ui;
	if (b == ButtonId::None) {
		return Taken::No;
	}
	for (const auto forward : {&gui::forwardAutomationButton, &gui::forwardMenuSaveButton, &gui::forwardMenuViewButton,
	                           &gui::forwardMenuAffectEntire}) {
		if (const std::optional<ActionResult> result = forward(b, on)) {
			return *result == ActionResult::DEALT_WITH ? Taken::Yes : Taken::TailOnly;
		}
	}
	// Fed to the scene, and the transport's tail kept off it: RECORD a browser or the recorder takes, PLAY the pattern
	// browser takes.
	if ((b == ButtonId::Record && (gui::browserTakesRecord() || gui::recorderTakesRecord(on)))
	    || (b == ButtonId::Play && gui::patternBrowserTakesPlay())) {
		return Taken::SceneOnly;
	}
	// The recorder's fill release: fed to the scene, then the root view's.
	if (gui::recorderPassesFillRelease(b, on)) {
		return gui::rootViewButtonAction(b, on) == ActionResult::DEALT_WITH ? Taken::SceneOnly : Taken::No;
	}
	return Taken::No;
}

Taken taken_if(bool took) {
	return took ? Taken::Yes : Taken::No;
}

} // namespace

deluge::ui::shell::HostForwards::Taken Guest::take_encoder(const deluge::ui::shell::UiEvent& event, uint32_t now_ms) {
	using deluge::ui::widgets::core::EncoderRole;
	namespace gui = deluge::gui::ui;
	switch (event.encoder) {
	case EncoderRole::GoldLower:
	case EncoderRole::GoldUpper:
		if (!gui::automationEditorTakesKnobs()) {
			return Taken::No;
		}
		gui::forwardAutomationGoldTurn(event.encoder == EncoderRole::GoldLower ? 0 : 1, event.delta);
		return Taken::Yes;
	case EncoderRole::Horizontal:
		return taken_if(gui::forwardMenuHorizontal(event.delta, now_ms).has_value()
		                || forward_root_scroll(true, event.delta));
	case EncoderRole::Vertical:
		return taken_if(gui::forwardMenuVertical(event.delta).has_value() || forward_root_scroll(false, event.delta)
		                || gui::forwardMarkerVertical(event.delta).has_value()
		                || gui::forwardBrowserVertical(event.delta).has_value());
	case EncoderRole::Select:
		if (gui::forwardAutomationSelectTurn(event.delta)) {
			return Taken::Yes;
		}
		// The menu edits only in the gestures `selectEncoderAction` listed, and not in learn mode.
		return taken_if(shell().stack().input_top().kind() == deluge::ui::scenes::menu::kMenuSceneKind
		                && (!deluge::ports::view::held_within(kSelectEncoderGestures) || gui::engine_mode_active()
		                    || gui::menuLearnMode()));
	default:
		return Taken::No;
	}
}

deluge::ui::shell::HostForwards::Taken Guest::take_forwarded(const deluge::ui::shell::UiEvent& event, uint32_t now_ms) {
	using deluge::ui::shell::ButtonId;
	using deluge::ui::shell::UiEvent;
	if (!is_open()) {
		return Taken::No;
	}
	Taken taken = Taken::No;
	const bool button = event.kind == UiEvent::Kind::Button || event.kind == UiEvent::Kind::EncoderButton;
	if (button && (event.button == ButtonId::ModEnc0 || event.button == ButtonId::ModEnc1)) {
		// A gold knob's push: the automation editor's, when it takes the knobs.
		if (deluge::gui::ui::automationEditorTakesKnobs()) {
			deluge::gui::ui::forwardAutomationGoldPush(event.button == ButtonId::ModEnc0 ? 0 : 1, event.on);
			taken = Taken::Yes;
		}
	}
	// The encoders' pushes (X and Y, SELECT, the tempo encoder's) are buttons to the forwards.
	else if (button) {
		taken = take_button(event.button, event.on);
	}
	else if (event.kind == UiEvent::Kind::Encoder) {
		taken = take_encoder(event, now_ms);
	}
	if (taken != Taken::No && is_open()) {
		arm_tick_soon();
	}
	return taken;
}

void Guest::tick_shell(uint32_t now_ms) {
	host_.tick(now_ms, Host::Guest);
}

void Guest::uis_taken_down() {
	// Never from inside the guest's tick, which would have its stack reset under it.
	deluge::contract::check(!host_.ticking(), "SHT1"_f);
	// The slicer's held audition names a row of the outgoing song's kit, and the drum creator's drum is in it: both
	// go whether the guest is up or not. A slice out cannot be dropped, which is why a MIDI next-song waits for it
	// (`PlaybackHandler::tryGlobalMIDICommands`).
	deluge::gui::ui::releaseShellSlicerBeforeClose();
	deluge::gui::ui::forgetShellDrumCreator();
	// The menu's context outlives the guest (its close paths read the root), so it names the outgoing song whether
	// the guest is up or not; and the services a root view's shell ticks read it too.
	deluge::gui::ui::forgetMenuContext();
	deluge::gui::ui::forgetShellServicesSong();
	deluge::ports::forgetRootViewOpens();
	if (!is_open()) {
		// A root view's scene names the outgoing song too; the root view that follows opens its own.
		if (host_.root_host()) {
			shell().stack().reset();
		}
		return;
	}
	// The recorder's take ends with no `ClearWorking`, and the shell's working animation goes here: the taker-down's
	// own animation is not the take's to end.
	deluge::gui::ui::endShellRecorderTakeForTeardown();
	// Everything, a root scene too: it names the outgoing song.
	shell().stack().reset();
	// As at the close: what the exits asked of the browser host is answered now.
	deluge::ports::deliverShellBrowserAnswers();
	shell().notices().disarm_working();
	shell().discard_pending_input();
	visit_without_editor_ = false;
	deluge::gui::ui::refreshShellSamplePreviewSounds();
}

void Guest::flush_pending_input() {
	if (flushing_ || !shell().input_pending()) {
		return;
	}
	flushing_ = true;
	tick_shell(host_.now_ms());
	flushing_ = false;
}

bool Guest::exit() {
	if (deluge::gui::ui::shellSliceOut()) {
		return false;
	}
	// Input fed since the last tick is the scene's that is up now; a BACK among it may leave nothing to remove.
	flush_pending_input();
	if (shell().stack().has_input_scene()
	    && shell().stack().input_top().kind() == deluge::ui::scenes::context_menu::kContextMenuSceneKind) {
		return false;
	}
	// One remove is one whole menu: the menu keeps its depth inside its one scene. What goes is the input top, not a
	// passive overlay drawn over it.
	if (shell().stack().has_input_scene_above_root()) {
		(void)shell().stack().remove(shell().stack().input_top().kind());
	}
	if (shell().stack().has_input_scene_above_root()) {
		// The stack moved and the next tick redraws it, but nothing outside a tick has asked for one.
		arm_tick_soon();
		return false;
	}
	close();
	return true;
}

bool Guest::root_keeps_popups() {
	const std::span<deluge::ui::shell::Scene* const> scenes = shell().stack().scenes();
	return host_.root_host().has_value() && !scenes.empty() && scenes[0]->is_root();
}

void Guest::clear_to_root() {
	const std::span<deluge::ui::shell::Scene* const> scenes = shell().stack().scenes();
	if (!root_keeps_popups()) {
		shell().stack().reset();
		return;
	}
	// The notices' scenes and the knob popup stay over the root, which shows them now: a popup outlives the scene that
	// raised it.
	std::array<deluge::ui::shell::SceneKind, deluge::ui::shell::kStackDepth> over{};
	size_t count = 0;
	for (size_t i = 1; i < scenes.size(); ++i) {
		if (!deluge::ui::shell::is_notice_scene(scenes[i]->kind()) && !scenes[i]->in_popup_slot()) {
			over[count++] = scenes[i]->kind();
		}
	}
	for (size_t i = count; i-- > 0;) {
		(void)shell().stack().remove(over[i]);
	}
	host_.draw_notice_popups_for(host_.root_host());
}

void Guest::close() {
	// Input fed since the last tick reaches the closing scenes first: a setting its turn wrote has applied by the time
	// the settings are saved, and an action a press filed is performed in them.
	flush_pending_input();
	// The menu's note arms are its own, run as it leaves the stack (`MenuScene::on_exit`), before the root view's
	// focus reads the note selection. A visit with no editor open (a song menu, the browser or recorder a view
	// opened) saves nothing; the settings menu's close saves.
	if (!visit_without_editor_) {
		deluge::gui::ui::saveSettingsBeforeClose();
	}
	// A drum the creator made and the browser was backed out of is deleted, as the sample browser's exit did.
	deluge::gui::ui::discardShellDrumCreatorBeforeClose();
	deluge::gui::ui::releaseShellSlicerBeforeClose();

	// The guest's own state goes, and a knob popup the root does not keep is handed off; then the guest's scenes go so
	// the next open starts clean.
	if (const CloseHook hook = close_hook(); hook != nullptr) {
		hook(host_.now_ms(), root_keeps_popups());
	}
	clear_to_root();
	// What the exits just run asked of the browser host (the sample browser stops its preview) is answered now: this
	// guest has no tick left to wait for.
	deluge::ports::deliverShellBrowserAnswers();
	// Anything still pending after the flush was for the scenes just emptied.
	shell().discard_pending_input();
	deluge::gui::ui::refreshShellSamplePreviewSounds();

	deluge::app::guest_closed();

	// The audition the note-row editor keeps ends with the menu, as `exitCompletely` ended it; a visit with no editor
	// leaves it, as `main`'s browser's and recorder's exits did. The pads still held stay held, out of the audition
	// mode: a main pad then edits notes again.
	if (!std::exchange(visit_without_editor_, false)) {
		deluge::ports::note_edit::leave_audition_mode();
	}
}

Guest& guest() {
	// SDRAM: the guest is menu-time state, never read by the audio tier or an interrupt.
	PLACE_SDRAM_BSS static Guest the_guest{ui_host()};
	return the_guest;
}

namespace {

/// @brief `Guest::take_forwarded`, as the shell asks it.
class GuestForwards final : public deluge::ui::shell::HostForwards {
public:
	Taken take(const deluge::ui::shell::UiEvent& event, uint32_t now_ms) override {
		return guest().take_forwarded(event, now_ms);
	}
	void root_may_have_moved() override {
		if (guest().is_open()) {
			Guest::refresh_root_facts();
		}
	}
};

} // namespace

deluge::ui::shell::HostForwards& guest_forwards() {
	PLACE_SDRAM_DATA static GuestForwards forwards; // its vtable pointer is a non-zero initial value
	return forwards;
}

} // namespace deluge::app
