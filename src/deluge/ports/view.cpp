#include "ports/view.h"

#include "board_config.h"
#include "ui/scenes/root_scene.h"
#include "ui/shell/scene.h"
#include "ui/shell/scene_stack.h"

import std.compat;

namespace deluge::ports::view {
namespace {

deluge::ui::shell::SceneStack*& installed() {
	PLACE_SDRAM_BSS static deluge::ui::shell::SceneStack* stack = nullptr;
	return stack;
}

} // namespace

void install(deluge::ui::shell::SceneStack* stack) {
	installed() = stack;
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

bool clip_screen_current() {
	return root_takes_input() && root().clip_minder;
}

} // namespace deluge::ports::view
