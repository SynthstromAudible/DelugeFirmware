#pragma once

/// @file
/// @brief What the ports read of the views up, from the shell's scene stack: the root view, whether it takes input,
///        and its facts.
///
/// The app installs its shell at construction. Until then, and with none installed, no root is up and nothing is held.

#include "ui/scenes/root_kinds.h" // IWYU pragma: export — the root views' kinds, by name
#include "ui/scenes/root_scene.h"
#include "ui/shell/gesture.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h" // IWYU pragma: export — the views' kinds are the shell's scene kinds

import std.compat;

namespace deluge::ui::shell {
class SceneStack;
class Shell;
} // namespace deluge::ui::shell

namespace deluge::ports::view {

/// @brief The gestures the reads answer with, named here for the legacy code that asks them.
using Gesture = deluge::ui::shell::Gesture;
/// @brief A root view's kind (`root_kinds.h`), named here for the legacy code that asks which root is up.
using RootKind = deluge::ui::shell::SceneKind;
using Gestures = deluge::ui::shell::Gestures;

/// @brief The board's buttons, named here for the legacy code that asks which are held.
using ButtonId = deluge::ui::shell::ButtonId;

/// @brief The shell the reads answer from; null for none.
void install(deluge::ui::shell::Shell* shell);

/// @return The shell installed; null for none.
[[nodiscard]] deluge::ui::shell::Shell* shell();

/// @return The installed shell's stack; null for none.
[[nodiscard]] deluge::ui::shell::SceneStack* stack();

/// @return The root view's facts; a plain view's with no root up.
[[nodiscard]] deluge::ui::scenes::RootFacts root();

/// @return Whether a root view is up and is the scene of @p kind (the keyboard is not the instrument clip view, whose
///        context it shares).
[[nodiscard]] bool root_is(deluge::ui::shell::SceneKind kind);

/// @brief The root's grid drawn again on the next tick, if a root view of @p kind is up.
void redraw_if_root(RootKind kind);

/// @return Whether the root view refuses a record toggle now (`RootScene::refuses_record_toggle`); false with none up.
[[nodiscard]] bool root_refuses_record_toggle();

/// @return Whether the root view refuses an undo or redo now (`RootScene::refuses_reversion`); false with none up.
[[nodiscard]] bool root_refuses_reversion();

/// @return Whether a song load has taken every scene down: no root view up, and nothing that takes input but the
///         load's own window.
[[nodiscard]] bool between_songs();

/// @brief The pads are drawn again on the shell's next tick: the main pads for @p main_pads, the sidebar for
///        @p sidebar. For a change the scenes cannot see as a model fact.
void redraw_grid(bool main_pads = true, bool sidebar = true);

/// @brief The whole screen asked to draw afresh (a UI over the root closed, the root changed, a notice ended): the
///        root view hears it at the next pending-UI pass (`RootScene::whole_screen_rendered`).
void redraw_screen();

/// @return Whether `redraw_screen` was asked since the last take; the ask is spent.
[[nodiscard]] bool take_screen_redraw();

/// @return Whether the root view takes input: nothing that takes input is open over it.
[[nodiscard]] bool root_takes_input();

/// @return The root view's kind; none with no root view up.
[[nodiscard]] std::optional<deluge::ui::shell::SceneKind> root_kind();

/// @return Whether the root view is the scene of @p kind and takes input (`root_is` and `root_takes_input`).
[[nodiscard]] bool current_is(deluge::ui::shell::SceneKind kind);

/// @return Whether the root view of @p kind is a clip screen (`RootFacts::clip_minder`), by its scene's facts now
///         whether or not it is up; false for none.
[[nodiscard]] bool clip_minder(std::optional<deluge::ui::shell::SceneKind> kind);

/// @return The kind of the scene taking input over the root; none while the root takes it, or with nothing up.
[[nodiscard]] std::optional<deluge::ui::shell::SceneKind> input_top();

/// @return Whether the view taking input is a clip screen: the root, being one, with nothing over it.
[[nodiscard]] bool clip_screen_current();

/// @return Everything the UI is in the middle of: what the shell's scenes and services hold, the note session's
///        auditions and held notes, a clip view's transition, and the engine's own stutter and loads.
[[nodiscard]] deluge::ui::shell::Gestures gestures();

/// @brief Hold @p held besides what the UI's owners hold, in place of what was staged before: a spec's stand-in for
///        a hold it does not drive through its owner. The app stages nothing.
void stage(deluge::ui::shell::Gestures held);

/// @return What is staged (`stage`).
[[nodiscard]] deluge::ui::shell::Gestures staged();

/// @return Whether @p g is held.
[[nodiscard]] bool held(deluge::ui::shell::Gesture g);

/// @return Whether nothing is held.
[[nodiscard]] bool none_held();

/// @return Whether the board holds button @p b, as the shell's input lowering has it.
[[nodiscard]] bool button_held(ButtonId b);

/// @return Whether SHIFT is held or latched.
[[nodiscard]] bool shift_held();

/// @return Whether everything held is one of @p allowed: true with nothing held.
[[nodiscard]] bool held_within(deluge::ui::shell::Gestures allowed);

/// @return Whether @p g is held and nothing else is.
[[nodiscard]] bool held_only(deluge::ui::shell::Gesture g);

/// @brief The gestures that go on alongside another, as a held audition does: a gate that legacy asked of its one
///        exclusive mode lets these through.
inline constexpr deluge::ui::shell::Gestures kConcurrentGestures{
    deluge::ui::shell::Gesture::Quantizing, deluge::ui::shell::Gesture::Stuttering,
    deluge::ui::shell::Gesture::Auditioning, deluge::ui::shell::Gesture::XEncoderHeld};

} // namespace deluge::ports::view
