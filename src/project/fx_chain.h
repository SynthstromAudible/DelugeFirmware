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

#include "plugin/state_handle.h"
#include "serialization/schema/reader.h"
#include "serialization/schema/report.h"
#include "serialization/schema/walk_context.h"
#include "serialization/schema/writer.h"
import deluge.serialization.value;

import std.compat;

namespace deluge::project {

/// @brief One effect of a chain, by its id: the chain's order.
struct FxSlot {
	std::string effect; ///< an effect id, e.g. "delay"
	bool operator==(const FxSlot&) const = default;
};

/// @brief A host owner's effects: their order (the master's split at the reverb returns), their state, which the
/// owner plays, and which of its values the owner's knobs edit (its saved view).
struct FxChain {
	std::vector<FxSlot> slots;
	std::optional<uint32_t> reverb_return; ///< the master's first slot after the reverb returns
	plugin::StateHandle effects;           ///< the effects' state, held for their plugin
	uint8_t mod_fx_param{1};               ///< which mod-FX value the knob edits: depth, feedback, offset
	uint8_t filter_type{0};                ///< which filter the knob edits: low-pass, high-pass, EQ
	bool operator==(const FxChain&) const = default;
};

/// @brief Which chain an Edit names: a kit's or an audio track's, by its output's id, or the song master's.
struct ChainAddress {
	enum class Kind : uint8_t { OUTPUT, SONG };
	Kind kind{Kind::OUTPUT};
	uint32_t id{0};
	bool operator==(const ChainAddress&) const = default;
};

/// @brief Where a chain runs, as the model names it.
enum class ChainHome : uint8_t { TRACK, MASTER };

/// @brief How the model reads and writes an owner element's chain without understanding effects: the host supplies it.
struct ChainCodec {
	/// The chain an owner element of @p home holds, its sync levels relative to @p tick_magnitude.
	FxChain (*decode)(const serialization::Value& element, ChainHome home, int32_t tick_magnitude) = nullptr;
	/// Writes @p chain's entries into @p element, in the order an owner element holds them, its sync levels relative
	/// to @p tick_magnitude.
	void (*encode)(const FxChain& chain, serialization::Value& element, int32_t tick_magnitude) = nullptr;
	/// Writes @p chain's node entries (a record) in stream, its sync levels relative to @p tick_magnitude.
	void (*write_entries)(const FxChain& chain, serialization::schema::Writer& out, int32_t tick_magnitude) = nullptr;
	/// The chain of @p home a node's entries hold, read in stream onto a new owner's chain, its sync levels relative to
	/// @p tick_magnitude; or why the entries could not be read and where.
	std::expected<FxChain, serialization::schema::LoadError> (*read_entries)(
	    serialization::schema::Reader& in, ChainHome home, int32_t tick_magnitude,
	    serialization::schema::WalkContext& walk) = nullptr;
};

} // namespace deluge::project
