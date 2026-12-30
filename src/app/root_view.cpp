#include "app/root_view.h"

#include "app/ui_host.h"
#include "base/notify/dirty_set.h"
#include "gui/ui/legacy_ui_modes.h"      // send_play_target
#include "gui/ui/shell_guest_services.h" // refreshShellRootFacts
#include "model/clip/clip.h"
#include "model/edits/clip_address_for.h"
#include "model/song/song.h"
#include "ports/clip_transition_running.h"
#include "ports/root_views.h"
#include "ports/vu_meter.h"
#include "project/clip_address.h"
#include "ui/scenes/root_scene.h"
#include "ui/scenes/services/clip_transition.h"
#include "ui/shell/scene.h"
#include "ui/shell/scene_stack.h"
#include "ui/shell/shell.h"
#include "ui/widgets/core/input.h"

import std.compat;

namespace deluge::app {

namespace {

/// @brief The song's current clip, where the view opens.
[[nodiscard]] std::optional<deluge::project::ClipAddress> current_clip() {
	const ::Clip* const clip = currentSong != nullptr ? currentSong->getCurrentClip() : nullptr;
	return clip != nullptr ? deluge::edits::clipAddressFor(*clip) : std::nullopt;
}

/// @brief The song's model the view opens over.
[[nodiscard]] const deluge::project::Song* current_model() {
	return currentSong != nullptr ? &currentSong->project : nullptr;
}

/// @return Whether the pads animate away from or into a view alone (a clip collapsing into the song, an explode or
///         implode): not a transition the shell plays, which its tick draws.
[[nodiscard]] bool pads_animate_alone() {
	using enum deluge::gui::ClipTransitionHold;
	const deluge::gui::ClipTransitionHold transition = deluge::gui::clip_transition_hold();
	return (transition == AudioClipCollapsing || transition == AudioClipExpanding
	        || transition == InstrumentClipCollapsing || transition == Explode || transition == Implode)
	       && !deluge::ui::scenes::services::clip_transition().running();
}

void redraw_pads() {
	deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
	deluge::base::notify::raise(deluge::base::notify::Dirty::GridSidebar);
	arm_tick_soon();
}

/// @brief @p event to the root scene of @p kind (`route_turn_to_root_scene`).
/// @return Whether the scene took it.
bool deliver_to_root_scene(deluge::ui::shell::SceneKind kind, const deluge::ui::shell::UiEvent& event) {
	UiHost& host = ui_host();
	if (host.root_kind() == kind) {
		return host.shell().route_to_root(event, host.now_ms());
	}
	deluge::ui::scenes::RootScene* const scene = deluge::ui::scenes::root_scene_of(host.shell().stack(), kind);
	if (currentSong == nullptr || scene == nullptr) {
		return false;
	}
	const std::optional<deluge::project::ClipAddress> at = current_clip();
	if (at != scene->clip()) {
		scene->open(at, &currentSong->project);
	}
	return host.shell().route_to(*scene, event, host.now_ms());
}

bool route_to_root_scene(deluge::ui::shell::SceneKind kind, const deluge::ui::shell::UiEvent& event) {
	const bool handled = deliver_to_root_scene(kind, event);
	arm_tick_soon();
	return handled;
}

[[nodiscard]] deluge::ui::shell::UiEvent turn_event(deluge::ui::widgets::core::EncoderRole role, int32_t offset) {
	return deluge::ui::shell::UiEvent{.kind = deluge::ui::shell::UiEvent::Kind::Encoder,
	                                  .encoder = role,
	                                  .delta = static_cast<int8_t>(std::clamp<int32_t>(offset, -127, 127))};
}

} // namespace

deluge::ui::scenes::RootScene& root_scene() {
	return *static_cast<deluge::ui::scenes::RootScene*>(ui_host().shell().stack().root());
}

bool open_root_view(deluge::ui::shell::SceneKind kind) {
	UiHost& host = ui_host();
	if (!deluge::ui::scenes::open_root(host.shell().stack(), kind, current_clip(), current_model())) {
		return false;
	}
	// What the guest holds about the root (the menus' greyout arm, the global controls' view): this view now.
	deluge::gui::ui::refreshShellRootFacts();
	host.shell().boot();
	root_focus_regained();
	return true;
}

void open_root_view_beneath(deluge::ui::shell::SceneKind kind) {
	if (!deluge::ui::scenes::open_root(ui_host().shell().stack(), kind, current_clip(), current_model(), true)) {
		return;
	}
	deluge::gui::ui::send_play_target(); // what PLAY starts from follows the shell's root
	deluge::gui::ui::refreshShellRootFacts();
	redraw_pads();
}

void root_focus_regained() {
	// The meter is not drawn until the view's next frame.
	deluge::ports::vu_meter().reset();
	root_scene().root_focus_regained();
	// The view showed whichever clip is current; undo comes back to it on another clip without opening it again.
	(void)root_follows_current_clip();
	deluge::ui::shell::SceneStack& stack = ui_host().shell().stack();
	if (stack.depth() > 0) {
		stack.input_top().on_resume();
	}
	redraw_pads();
}

bool root_follows_current_clip() {
	if (currentSong == nullptr) {
		return false;
	}
	const std::optional<deluge::project::ClipAddress> at = current_clip();
	if (at == root_scene().clip()) {
		return false;
	}
	root_scene().open(at, &currentSong->project);
	return true;
}

void root_navigation_restored() {
	root_scene().navigation_restored();
	arm_tick_soon();
}

void root_frame() {
	if (ui_host().current_host() == Host::Root) {
		root_scene().root_frame();
	}
}

void tick_root() {
	if (pads_animate_alone()) {
		return;
	}
	UiHost& host = ui_host();
	const uint32_t now = host.now_ms();
	host.tick(now, Host::Root);
	// After the tick, which drew and sent the scene's frame: the view or UI a press asked for opens over it.
	deluge::ports::dispatchRootViewOpens();
	if (pads_animate_alone()) {
		return; // the session's transition has begun
	}
	host.rearm(now, Host::Root);
}

void root_screen_redrawn() {
	if (root_scene().whole_screen_rendered(ui_host().now_ms())) {
		deluge::base::notify::raise(deluge::base::notify::Dirty::Oled);
		arm_tick_soon();
	}
}

bool route_turn_to_root_scene(deluge::ui::shell::SceneKind kind, deluge::ui::widgets::core::EncoderRole role,
                              int32_t offset) {
	return route_to_root_scene(kind, turn_event(role, offset));
}

bool route_pad_to_root_scene(deluge::ui::shell::SceneKind kind, int32_t x, int32_t y, int32_t velocity) {
	return route_to_root_scene(kind, pad_event(x, y, velocity));
}

bool route_gold_turn_to_root(int32_t which, int32_t offset) {
	UiHost& host = ui_host();
	using deluge::ui::widgets::core::EncoderRole;
	return host.shell().route_to_root(turn_event(which == 0 ? EncoderRole::GoldLower : EncoderRole::GoldUpper, offset),
	                                  host.now_ms());
}

} // namespace deluge::app
