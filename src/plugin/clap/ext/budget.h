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

#include <clap/host.h>
#include <clap/plugin.h>

#include <cstdint>

/// @file
/// @brief deluge.budget: an instrument's voices in the host's cycle budget, and the host's side of it. The plugin's
/// table answers the host's cull walk; the host's table admits notes and names the voice clock. An effect's table
/// gives its cost a sample.
namespace deluge::plugin::clap {

inline constexpr const char* kBudgetExt = "com.synthstrom.deluge.budget/1";          ///< The plugin's table.
inline constexpr const char* kBudgetHostExt = "com.synthstrom.deluge.budget-host/1"; ///< The host's table.

/// @brief The plugin's budget: what one more note costs, its best victim, and that victim's cull. Audio tier, or
/// with the render held out.
struct DelugeBudget {
	/// Cycles per block one more note adds.
	uint32_t (*marginal_cost)(const clap_plugin_t* plugin);
	/// Its best victim's rating on the legacy voice's scale (higher goes first); false when it has no voice. With
	/// @p skip_leaving, voices already leaving are passed over.
	bool (*cull_rating)(const clap_plugin_t* plugin, bool skip_leaving, uint32_t* rating);
	/// Starts the rated victim's one-block fade; @p kind is a plugin::CullKind.
	void (*cull)(const clap_plugin_t* plugin, uint8_t kind);
	/// Its distinct sounding voices.
	uint32_t (*voice_count)(const clap_plugin_t* plugin);
};

inline constexpr const char* kEffectCostExt = "com.synthstrom.deluge.effect-cost/1"; ///< An effect's cost.

/// @brief An effect's place in the budget: a chain costs per layer, not per note.
struct DelugeEffectCost {
	/// Cycles a sample at the activated rate.
	uint32_t (*cost_per_sample)(const clap_plugin_t* plugin);
};

/// @brief The host's budget, called from the plugin's process.
struct DelugeBudgetHost {
	/// Books @p cycles per block for a note about to start; over budget the host culls the best victim of every
	/// participant, the caller included, first.
	void (*admit)(const clap_host_t* host, uint32_t cycles);
	/// 0 calm, higher under CPU pressure.
	int32_t (*direness)(const clap_host_t* host);
	/// The voice clock's tick, from 1: the steal order across instruments.
	uint32_t (*clock)(const clap_host_t* host);
};

} // namespace deluge::plugin::clap
