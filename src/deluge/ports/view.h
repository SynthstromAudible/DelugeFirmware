#pragma once

/// @file
/// @brief What the ports read of the views up, from the shell's scene stack: the root view, whether it takes input,
///        and its facts.
///
/// The app installs its shell's stack at construction. Until then, and with none installed, no root is up.

#include "ui/scenes/root_scene.h"
#include "ui/shell/scene.h"

import std.compat;

namespace deluge::ui::shell {
class SceneStack;
}

namespace deluge::ports::view {

/// @brief The stack the reads answer from; null for none.
void install(deluge::ui::shell::SceneStack* stack);

/// @return The stack installed; null for none.
[[nodiscard]] deluge::ui::shell::SceneStack* stack();

/// @return The root view's facts; a plain view's with no root up.
[[nodiscard]] deluge::ui::scenes::RootFacts root();

/// @return Whether a root view is up and is the scene of @p kind (the keyboard is not the instrument clip view, whose
///        context it shares).
[[nodiscard]] bool root_is(deluge::ui::shell::SceneKind kind);

/// @return Whether the root view takes input: nothing that takes input is open over it.
[[nodiscard]] bool root_takes_input();

/// @return The kind of the scene taking input over the root; none while the root takes it, or with nothing up.
[[nodiscard]] std::optional<deluge::ui::shell::SceneKind> input_top();

/// @return Whether the view taking input is a clip screen: the root, being one, with nothing over it.
[[nodiscard]] bool clip_screen_current();

} // namespace deluge::ports::view
