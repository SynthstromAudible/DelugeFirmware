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

#include "model/project_bridge/param_selection.h"

#include "definitions_cxx.hpp"
#include "model/project_bridge/param_ids.h"
#include "modulation/params/param.h"
#include "modulation/params/param_collection.h"
#include "project/owner_plugin.h"
#include "project/param_address.h"
#include "util/misc.h"
import std.compat;

namespace deluge::bridge {

namespace params = deluge::modulation::params;
using deluge::project::PluginParam;

namespace {

constexpr RuntimeParam kNoRuntimeParam{params::Kind::None, static_cast<int32_t>(params::kNoParamID)};

/// Whether @p value is one of params::Kind's values.
bool isKind(int32_t value) {
	return value >= util::to_underlying(params::Kind::None) && value <= util::to_underlying(params::Kind::Arp);
}

} // namespace

std::optional<PluginParam> pluginParamOf(params::Kind kind, int32_t index) {
	if (kind == params::Kind::None) {
		return std::nullopt;
	}
	const project::OwnerPlugin plugin = kind == params::Kind::UnpatchedGlobal ? project::OwnerPlugin::GLOBAL_EFFECTABLE
	                                                                          : project::OwnerPlugin::INSTRUMENT;
	const std::optional<deluge::project::ParamTarget> target = targetOf(plugin, kind, index);
	if (!target) {
		return std::nullopt;
	}
	return PluginParam{.plugin = plugin, .target = *target};
}

std::optional<RuntimeParam> selectionPairOf(const std::optional<PluginParam>& selection) {
	return selection ? runtimeParamOf(selection->plugin, selection->target) : std::nullopt;
}

RuntimeParam runtimePairOf(const std::optional<PluginParam>& selection) {
	return selectionPairOf(selection).value_or(kNoRuntimeParam);
}

std::optional<PluginParam> clipSelectionOfFile(int32_t kind, int32_t id) {
	if (id == kNoRuntimeParam.index || !isKind(kind)) {
		return std::nullopt;
	}
	const auto read = static_cast<params::Kind>(kind);
	if (read == params::Kind::None || (read == params::Kind::Expression && id >= kNumExpressionDimensions)) {
		return deluge::project::midi_cc_param(id);
	}
	return pluginParamOf(read, id);
}

std::optional<PluginParam> songSelectionOfFile(int32_t kind, int32_t id) {
	if (id == kNoRuntimeParam.index || !isKind(kind)) {
		return std::nullopt;
	}
	return pluginParamOf(static_cast<params::Kind>(kind), id);
}

bool isCableCollection(ParamCollection* collection) {
	return collection != nullptr && collection->getParamKind() == params::Kind::PatchCable;
}

} // namespace deluge::bridge
