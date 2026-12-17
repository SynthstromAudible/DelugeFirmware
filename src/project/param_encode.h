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

/// @file
/// @brief A param set, its expression, a MIDI clip's CCs and an owner's baselines as a layered file writes them: the
/// one writer the firmware's song save and the document's encode share. Each lane is written as encode_layered_lane
/// writes it, and only while held unless its member says otherwise.

#include "plugin/types/param.h"
#include "plugin/types/param_naming.h"
#include "plugin/types/set_layout.h"
#include "project/baseline_names.h"
#include "project/baselines.h"
#include "project/instrument_slot.h"
#include "project/param_automation.h"
#include "serialization/value.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string>

namespace deluge::project {

/// @brief How encode_set writes a set.
struct SetEncode {
	/// The plugin whose layout and names the set's element has.
	const plugin::ParamNaming* naming{nullptr};
	/// Whether the lanes' automation is written.
	bool with_nodes{true};
	/// Which params and cables are live in the owner's configuration.
	plugin::LiveTargets live{};
	/// The instrument codec, which writes the set's cables and names them; null: the set has none to write.
	const InstrumentCodec* instruments{nullptr};
};

/// @brief The members of @p set's param element, in its naming's layout: each lane its member's rule writes, each group
/// element (an empty one too), the arp's lanes (a kit arp's starts, with no nodes, for a set with no arp) and the
/// cables, every cable's `amount` written held or not.
/// @param set The set.
/// @param how How it is written.
/// @return A map of the element's param members, for the element's own members around them.
[[nodiscard]] serialization::Value encode_set(const DocParamManager& set, const SetEncode& how);

/// @brief A clip's or note row's `expressionData`: each MPE dimension that holds something.
/// @param expression The set's expression lanes.
/// @param with_nodes Whether their automation is written.
/// @return The element, or nullopt when no dimension holds anything (the element is left out).
[[nodiscard]] std::optional<serialization::Value> encode_expression_data(const DocParamSet& expression,
                                                                         bool with_nodes);

/// @brief The CC number a MIDI clip's `param` names as `none`.
inline constexpr uint8_t kNoCc = 123;

/// @brief A MIDI clip's `midiParams`: a `param` member per CC lane, in the list's order, holding its `cc` (a number,
/// or `none`) and its lane as `value` while held. The key repeats, as the firmware writes it.
/// @param ccs        The clip's CC lanes.
/// @param with_nodes Whether their automation is written.
/// @return The element, or nullopt for no CCs (the element is left out).
[[nodiscard]] std::optional<serialization::Value> encode_midi_params(std::span<const DocMidiParam> ccs,
                                                                     bool with_nodes);

/// @brief One owner's baseline tags, and whether a baseline had no name to be written under.
struct EncodedBaselines {
	serialization::Value members; ///< each tag the owner has a nonzero entry for
	bool unnamed{false};          ///< a nonzero baseline no table names was left out: a reload would read it as 0
};

/// @brief The baseline tags (project/baseline_names.h) of an owner's @p table: a sound's params, those of its naming's
/// first block under one tag and the rest under another, its routes' amounts and their polarities other than bipolar; a
/// kit's or audio track's params; a MIDI track's CCs. An entry at 0 is left out, and a tag with none.
/// @param table     The owner's baselines.
/// @param holder    What the owner's element is.
/// @param naming    The names of its params; null: none are written.
/// @param route_key How the instrument names a route; null: no route is written.
[[nodiscard]] EncodedBaselines encode_baselines(const DocBaselines& table, BaselineHolder holder,
                                                const plugin::ParamNaming* naming,
                                                std::string (*route_key)(plugin::ParamId depth));

} // namespace deluge::project
