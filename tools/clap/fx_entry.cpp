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

/// @file
/// @brief The slot kinds' CLAP entry: one factory over the kind list, each kind a desktop CLAP effect made by the same
/// adapter the firmware hosts it through.

#include "effects/kinds/kinds.h"

#include <clap/entry.h>
#include <clap/factory/plugin-factory.h>
#include <clap/version.h>

#include <cstring>

namespace {

namespace kinds = deluge::effects::kinds;

const clap_plugin_factory_t kFactory{
    .get_plugin_count =
        [](const clap_plugin_factory_t* /*factory*/) { return static_cast<uint32_t>(kinds::kKindIds.size()); },
    .get_plugin_descriptor = [](const clap_plugin_factory_t* /*factory*/,
                                uint32_t index) { return kinds::descriptor(index); },
    .create_plugin = [](const clap_plugin_factory_t* /*factory*/, const clap_host_t* host,
                        const char* id) -> const clap_plugin_t* { return kinds::create_kind(host, id); },
};

} // namespace

extern "C" {
// NOLINTNEXTLINE(readability-identifier-naming): CLAP's entry symbol
CLAP_EXPORT const clap_plugin_entry_t clap_entry{
    .clap_version = CLAP_VERSION,
    .init = [](const char* /*path*/) { return true; },
    .deinit = [] {},
    .get_factory = [](const char* id) -> const void* {
	    return std::strcmp(id, CLAP_PLUGIN_FACTORY_ID) == 0 ? &kFactory : nullptr;
    },
};
}
