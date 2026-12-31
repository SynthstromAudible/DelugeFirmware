#pragma once

/// @file
/// @brief The app's root as the legacy layers see it: the root scene on the firmware's runtime shell, whichever stack a
///        rig installs as the view port.

#include "app/ui_host.h"
#include "ports/view.h"

namespace deluge::ui::scenes::spec {

/// @return The kind of the root scene on the runtime's shell, if one is up.
[[nodiscard]] inline std::optional<deluge::ports::view::RootKind> app_root_kind() {
	return deluge::app::ui_host().root_kind();
}

/// @return Whether the runtime's root scene is of @p kind.
[[nodiscard]] inline bool app_root_is(deluge::ports::view::RootKind kind) {
	return app_root_kind() == kind;
}

/// @return Whether the root view is the current UI, showing the root scene of @p kind.
[[nodiscard]] inline bool app_current_is(deluge::ports::view::RootKind kind) {
	return deluge::app::ui_host().current_host() == deluge::app::Host::Root && app_root_is(kind);
}

/// @return Whether @p host is the root view, showing the root scene of @p kind.
[[nodiscard]] inline bool root_view_is(std::optional<deluge::app::Host> host, deluge::ports::view::RootKind kind) {
	return host == deluge::app::Host::Root && app_root_is(kind);
}

} // namespace deluge::ui::scenes::spec
