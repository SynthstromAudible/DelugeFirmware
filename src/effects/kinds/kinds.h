/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#pragma once

#include "plugin/instrument.h"

#include <clap/host.h>
#include <clap/plugin.h>

#include <array>
#include <cstddef>
#include <span>
#include <string_view>

/// @file
/// @brief The slot kinds: a compile-time list of the built-in effects, made a runtime table. Adding a kind is one
/// entry here and one case in kinds.cpp.
namespace deluge::effects::kinds {

/// @brief Every kind's CLAP id, in the list's order.
inline constexpr std::array<std::string_view, 5> kKindIds{"deluge.fx.svf", "deluge.fx.ladder", "deluge.fx.string",
                                                          "deluge.fx.modal", "deluge.fx.sympathetic"};

/// @return The CLAP descriptor of the kind at @p index of kKindIds, or null past the end.
[[nodiscard]] const clap_plugin_descriptor_t* descriptor(std::size_t index);

/// @brief Makes the kind @p id for @p host, a KindFactory: the plugin over the host's ClapHost, its init still to
/// come. @return null for an id not in the list.
[[nodiscard]] const clap_plugin_t* create_kind(const clap_host_t* host, std::string_view id);

/// @return The params of the kind @p id, in its order; empty for an id not in the list.
[[nodiscard]] std::span<const plugin::FloatParam> kind_params(std::string_view id);

} // namespace deluge::effects::kinds
