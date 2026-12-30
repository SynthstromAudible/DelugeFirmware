#pragma once

/// @file
/// @brief The root view: whichever root scene is the root of the one shell (`app/ui_host.h`), and what opens, ticks
///        and drives it.
///
/// A menu the guest opens over the root goes on top of the scene, and closes back to it. While the root view is the
/// current host it ticks the shell; while a menu is open over it, the input the guest passes down (the menu's vertical
/// turns, a button it hands on) reaches the root scene alone.

#include "ui/scenes/root_scene.h"
#include "ui/shell/scene.h"
#include "ui/widgets/core/input.h"

import std.compat;

namespace deluge::app {

/// @return The root scene; call only while a root scene is up (`UiHost::root_host`).
[[nodiscard]] deluge::ui::scenes::RootScene& root_scene();

/// @brief Open the root scene of @p kind as the root, on the song's current clip, and give it the focus.
/// @return Whether the stack took it; false for a kind with no root scene.
bool open_root_view(deluge::ui::shell::SceneKind kind);

/// @brief Open the root scene of @p kind as the root beneath what is open over it, on the current clip, with no focus.
void open_root_view_beneath(deluge::ui::shell::SceneKind kind);

/// @brief The root view is the current host again: its meter restarts, its scene follows the current clip and resumes,
///        and its pads redraw.
void root_focus_regained();

/// @brief Open the root scene on the current clip when it is open on another: one a kit swap handed the current clip
///        on from (its copy), or an undo's original.
/// @return Whether it opened again.
bool root_follows_current_clip();

/// @brief The song's clip scroll and zoom changed under the view (an undo): the scene takes them, sliding, as
///        `main`'s `TimelineView::initiateXScroll` and `initiateXZoom` did.
void root_navigation_restored();

/// @brief The root scene's per-frame steps (`RootScene::root_frame`), while the root view is the current host.
void root_frame();

/// @brief The root view's tick: the shell's, then the views a press asked for opened over it, then the next wake.
///        While a clip transition the pads play alone runs, the shell neither draws nor re-arms.
void tick_root();

/// @brief A whole-screen redraw (`ports::view::redraw_screen`: a UI over the view closed, a popup ended, a mod
///        encoder's push): the root scene is told, and redraws on the next frame when its screen changed for it.
void root_screen_redrawn();

/// @name The root scene's own input, from a UI over the view that hands it on
/// A root scene a UI names, through the shell's root while it is the root, else to the scene itself on the current
/// clip, as `main`'s UIs drove a view by name whichever view was the root (the preset browser's and the marker
/// editor's clip view over the keyboard).
/// @{
/// @return Whether the root scene of @p kind took the turn.
bool route_turn_to_root_scene(deluge::ui::shell::SceneKind kind, deluge::ui::widgets::core::EncoderRole role,
                              int32_t offset);
/// @return Whether the root scene of @p kind took the pad.
bool route_pad_to_root_scene(deluge::ui::shell::SceneKind kind, int32_t x, int32_t y, int32_t velocity);
/// @brief Gold knob @p which's turn by @p offset to the root scene, whichever host is current: for a root whose own
///        editor claims the gold knobs ahead of the shared ones.
/// @return Whether the root scene took it.
bool route_gold_turn_to_root(int32_t which, int32_t offset);
/// @}

} // namespace deluge::app
