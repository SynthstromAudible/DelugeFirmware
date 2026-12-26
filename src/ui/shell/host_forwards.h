#pragma once

/// @file
/// @brief What a host still decides around the shell's routing while the shell reads the board.

#include "ui/shell/scene.h"

import std.compat;

namespace deluge::ui::shell {

/// @brief A host's own arms for the input a scene over the root takes, asked before the scene: what its legacy UI
///        ran around feeding the shell, until each is the scenes' and services' own.
class HostForwards {
public:
	HostForwards() = default;
	HostForwards(const HostForwards&) = delete;
	HostForwards& operator=(const HostForwards&) = delete;
	HostForwards(HostForwards&&) = delete;
	HostForwards& operator=(HostForwards&&) = delete;
	virtual ~HostForwards() = default;

	/// @brief Asked for each lowered event but a pad while a scene stacked over the root takes input, after the stacked
	///        scenes' hand-on (`Scene::hand_on`) and before the input top.
	/// @param event The event. @param now_ms The wall clock.
	/// @return Whether the host took it, so no scene and no service sees it.
	virtual bool take(const UiEvent& event, uint32_t now_ms) = 0;
};

} // namespace deluge::ui::shell
