#pragma once

/// @file
/// @brief The ports' reach into a shell, for a spec whose shell is not the app's: what the ports read of the board
///        and of the views up comes from the spec's shell while it lives, and from the one before after it.

#include "ports/board.h"
#include "ports/view.h"
#include "ui/shell/scene.h"
#include "ui/shell/scene_stack.h"
#include "ui/shell/shell.h"

import std.compat;

namespace deluge::ui::scenes::spec {

/// @brief Install @p shell's lowering and stack in the ports' reaches for this object's lifetime.
class ReachShell {
public:
	explicit ReachShell(deluge::ui::shell::Shell& shell)
	    : lowering_(deluge::ports::board::lowering()), stack_(deluge::ports::view::stack()) {
		deluge::ports::board::install(&shell.lowering());
		deluge::ports::view::install(&shell.stack());
	}
	~ReachShell() {
		deluge::ports::board::install(lowering_);
		deluge::ports::view::install(stack_);
	}
	ReachShell(const ReachShell&) = delete;
	ReachShell& operator=(const ReachShell&) = delete;

private:
	deluge::ui::shell::InputLowering* lowering_;
	deluge::ui::shell::SceneStack* stack_;
};

/// @brief The installed stack's root made the scene of @p kind for this object's lifetime, as legacy's root is set
///        with no view opening: the root before is put back after, or the root taken away when there was none.
class RootAs {
public:
	explicit RootAs(deluge::ui::shell::SceneKind kind) {
		deluge::ui::shell::SceneStack* const s = deluge::ports::view::stack();
		if (s == nullptr) {
			return;
		}
		if (const deluge::ui::shell::Scene* root = s->root(); root != nullptr) {
			saved_ = root->kind();
		}
		(void)s->replace_root(deluge::ui::shell::SceneId{.kind = kind});
	}
	~RootAs() {
		deluge::ui::shell::SceneStack* const s = deluge::ports::view::stack();
		if (s == nullptr) {
			return;
		}
		if (saved_.has_value()) {
			(void)s->replace_root(deluge::ui::shell::SceneId{.kind = *saved_});
		}
		else {
			while (s->depth() > 0) {
				s->pop(deluge::ui::shell::SceneKind::Null);
			}
		}
	}
	RootAs(const RootAs&) = delete;
	RootAs& operator=(const RootAs&) = delete;

private:
	std::optional<deluge::ui::shell::SceneKind> saved_;
};

} // namespace deluge::ui::scenes::spec
