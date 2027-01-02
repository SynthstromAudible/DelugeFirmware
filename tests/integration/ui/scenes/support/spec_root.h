#pragma once

/// @file
/// @brief A root view whose facts a spec sets, registered beside the app's scenes at a kind of its own.

#include "project/clip_address.h"
#include "ui/scenes/registry.h"
#include "ui/scenes/root_scene.h"

import std.compat;
import deluge.ui.shell.scene;
import deluge.ui.shell.scene_stack;

namespace deluge::ui::scenes::spec {

/// @brief A root view that claims no input and answers the facts it is given.
class SpecRoot final : public RootScene {
public:
	/// The kind it registers at, which no app scene takes.
	static constexpr shell::SceneKind kKind = static_cast<shell::SceneKind>(shell::kMaxSceneKinds - 1);

	[[nodiscard]] shell::SceneKind kind() const override { return kKind; }
	shell::Result handle(const shell::UiEvent& /*event*/, const shell::UiContext& /*ctx*/) override {
		return shell::Result::unhandled();
	}
	[[nodiscard]] RootFacts root_facts() const override { return facts; }
	void open(std::optional<deluge::project::ClipAddress> /*clip*/, const deluge::project::Song* /*model*/) override {}
	[[nodiscard]] std::optional<deluge::project::ClipAddress> clip() const override { return std::nullopt; }

	RootFacts facts;
};

/// @brief The app's scenes with a `SpecRoot` beside them. Build the stack over `registry()`, and `set` the root's facts
///        to put it at the bottom.
struct WithSpecRoot {
	SpecRoot root;
	std::array<shell::Scene*, shell::kMaxSceneKinds> table{};

	WithSpecRoot() {
		const shell::SceneRegistry app = scene_registry();
		std::ranges::copy(app.by_kind, table.begin());
		table[static_cast<size_t>(SpecRoot::kKind)] = &root;
	}
	WithSpecRoot(const WithSpecRoot&) = delete;
	WithSpecRoot& operator=(const WithSpecRoot&) = delete;

	[[nodiscard]] shell::SceneRegistry registry() const { return {std::span<shell::Scene* const>{table}}; }

	/// @brief Give the root @p facts, and put it at the bottom of @p stack when it is not there yet.
	void set(shell::SceneStack& stack, const RootFacts& facts) {
		root.facts = facts;
		if (stack.root() != &root) {
			(void)stack.insert_root({SpecRoot::kKind});
		}
	}
};

} // namespace deluge::ui::scenes::spec
