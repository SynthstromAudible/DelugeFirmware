#pragma once

/// @file
/// @brief A scene opened through the guest over the view: the one way the hosts' browsers, menus and editors come up.

#include <cstdint>

namespace deluge::ui::shell {
struct SceneId;
} // namespace deluge::ui::shell

namespace deluge::gui::shell_host {

/// @brief Open @p scene, its context bound already: pushed over the open guest, or in a new guest over the view, as
///        legacy opens a UI with no editor (its close saves no settings and leaves the UI mode alone); whatever popup
///        legacy's display holds does not stay over it.
/// @return Whether the scene came up; on false the caller unbinds what it bound for it.
[[nodiscard]] bool open_guest_scene(const deluge::ui::shell::SceneId& scene);

} // namespace deluge::gui::shell_host
