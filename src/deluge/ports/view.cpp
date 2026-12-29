#include "ports/view.h"

#include "base/notify/dirty_set.h"
#include "board_config.h"
#include "gui/ui/shell_runtime.h"
#include "model/song/song.h"
#include "ports/clip_transition_running.h"
#include "ports/engine_host.h"
#include "ports/note_edit_seam.h"
#include "ui/scenes/arranger/arranger_scene.h"
#include "ui/scenes/arranger/arranger_state.h"
#include "ui/scenes/root_scene.h"
#include "ui/shell/gesture.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"
#include "ui/shell/scene_stack.h"
#include "ui/shell/shell.h"

import std.compat;

namespace deluge::ports::view {
namespace {

deluge::ui::shell::Gestures& staged_gestures() {
	PLACE_SDRAM_BSS static deluge::ui::shell::Gestures held;
	return held;
}

deluge::ui::shell::Shell*& installed_shell() {
	PLACE_SDRAM_BSS static deluge::ui::shell::Shell* shell = nullptr;
	return shell;
}

deluge::ui::shell::SceneStack* installed() {
	deluge::ui::shell::Shell* const s = installed_shell();
	return s != nullptr ? &s->stack() : nullptr;
}

} // namespace

void install(deluge::ui::shell::Shell* shell) {
	installed_shell() = shell;
}

deluge::ui::shell::Shell* shell() {
	return installed_shell();
}

deluge::ui::shell::SceneStack* stack() {
	return installed();
}

deluge::ui::scenes::RootFacts root() {
	deluge::ui::shell::SceneStack* const s = installed();
	return s != nullptr ? deluge::ui::scenes::root_facts_of(*s) : deluge::ui::scenes::RootFacts{};
}

bool root_is(deluge::ui::shell::SceneKind kind) {
	deluge::ui::shell::SceneStack* const s = installed();
	if (s == nullptr) {
		return false;
	}
	const deluge::ui::shell::Scene* const root = s->root();
	return root != nullptr && root->is_root() && root->kind() == kind;
}

void redraw_if_root(RootKind kind) {
	if (!root_is(kind)) {
		return;
	}
	base::notify::raise(base::notify::Dirty::GridMain);
	base::notify::raise(base::notify::Dirty::GridSidebar);
	gui::ui::ShellRuntime::armTickSoon();
}

namespace {
const deluge::ui::scenes::RootScene* root_scene() {
	deluge::ui::shell::SceneStack* const s = installed();
	deluge::ui::shell::Scene* const root = s != nullptr ? s->root() : nullptr;
	return root != nullptr && root->is_root() ? static_cast<const deluge::ui::scenes::RootScene*>(root) : nullptr;
}
} // namespace

bool root_refuses_record_toggle() {
	const deluge::ui::scenes::RootScene* const root = root_scene();
	return root != nullptr && root->refuses_record_toggle();
}

bool root_refuses_reversion() {
	const deluge::ui::scenes::RootScene* const root = root_scene();
	return root != nullptr && root->refuses_reversion();
}

void redraw_grid(bool main_pads, bool sidebar) {
	if (main_pads) {
		deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
	}
	if (sidebar) {
		deluge::base::notify::raise(deluge::base::notify::Dirty::GridSidebar);
	}
	if (main_pads || sidebar) {
		deluge::gui::ui::ShellRuntime::armTickSoon();
	}
}

namespace {
/// Set by `redraw_screen`, spent by `take_screen_redraw`.
bool g_screen_redraw;
} // namespace

void redraw_screen() {
	g_screen_redraw = true;
}

bool take_screen_redraw() {
	return std::exchange(g_screen_redraw, false);
}

bool between_songs() {
	deluge::ui::shell::SceneStack* const s = installed();
	if (s == nullptr) {
		return true;
	}
	return !root_kind() && (!s->has_input_scene() || s->input_top().kind() == deluge::ui::shell::SceneKind::Loading);
}

bool root_takes_input() {
	const deluge::ui::shell::SceneStack* const s = installed();
	return s != nullptr && deluge::ui::scenes::root_takes_input(*s);
}

std::optional<deluge::ui::shell::SceneKind> input_top() {
	deluge::ui::shell::SceneStack* const s = installed();
	if (s == nullptr || !s->has_input_scene() || deluge::ui::scenes::root_takes_input(*s)) {
		return std::nullopt;
	}
	return s->input_top().kind();
}

std::optional<deluge::ui::shell::SceneKind> root_kind() {
	deluge::ui::shell::SceneStack* const s = installed();
	const deluge::ui::shell::Scene* const root = s != nullptr ? s->root() : nullptr;
	return root != nullptr && root->is_root() ? std::optional{root->kind()} : std::nullopt;
}

bool current_is(deluge::ui::shell::SceneKind kind) {
	return root_is(kind) && root_takes_input();
}

bool clip_minder(std::optional<deluge::ui::shell::SceneKind> kind) {
	const deluge::ui::shell::SceneStack* const s = installed();
	if (s == nullptr || !kind) {
		return false;
	}
	const deluge::ui::scenes::RootScene* const scene = deluge::ui::scenes::root_scene_of(*s, *kind);
	return scene != nullptr && scene->root_facts().clip_minder;
}

bool clip_screen_current() {
	return root_takes_input() && root().clip_minder;
}

deluge::ui::shell::Gestures gestures() {
	using deluge::ui::shell::Gesture;
	deluge::ui::shell::Gestures held = note_edit::gestures();
	if (const deluge::ui::shell::Shell* const s = installed_shell(); s != nullptr) {
		held |= s->gestures();
	}
	held.set(Gesture::ClipTransition, deluge::gui::clip_transition_holds());
	// The arranger's sidebar drawn under another root (the performance view's) holds a track's audition there too.
	const deluge::ui::shell::SceneStack* const st = installed();
	const bool arranger_stacked =
	    st != nullptr && std::ranges::any_of(st->scenes(), [](const deluge::ui::shell::Scene* scene) {
		    return scene->kind() == deluge::ui::scenes::arranger::kArrangerSceneKind;
	    });
	if (!arranger_stacked) {
		held |= deluge::ui::scenes::arranger::arranger_scene().gestures();
	}
	held.set(Gesture::Stuttering, currentSong != nullptr && currentSong->live.stutter.active());
	held.set(Gesture::Loading, load_gate_closed());
	return held | staged_gestures();
}

void stage(deluge::ui::shell::Gestures held) {
	staged_gestures() = held;
}

deluge::ui::shell::Gestures staged() {
	return staged_gestures();
}

bool held(deluge::ui::shell::Gesture g) {
	return gestures().has(g);
}

bool none_held() {
	return gestures().none();
}

bool button_held(deluge::ui::shell::ButtonId b) {
	return gui::ui::shellRuntime().shell().lowering().held().has(b);
}

bool shift_held() {
	return gui::ui::shellRuntime().shell().lowering().shift();
}

bool held_within(deluge::ui::shell::Gestures allowed) {
	return gestures().within(allowed);
}

bool held_only(deluge::ui::shell::Gesture g) {
	return gestures() == deluge::ui::shell::Gestures{g};
}

} // namespace deluge::ports::view
