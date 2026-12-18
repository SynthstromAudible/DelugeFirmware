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

#include "effects/schema/chain_node.h"

#include "effects/chain.h"
#include "plugin/plugin.h"
#include "serialization/schema/reader.h"
#include "serialization/schema/report.h"
#include "serialization/schema/traversal.h"
#include "serialization/schema/walk_context.h"
#include "serialization/schema/writer.h"

import std.compat;

namespace deluge::effects::schema {

void write_chain_node(const ChainNode& node, serialization::schema::Writer& out, const plugin::CodecContext& context) {
	const serialization::schema::WalkContext walk{context};
	serialization::schema::encode_record(kChainNodeDesc, &node, out, walk);
}

std::expected<ChainNode, serialization::schema::LoadError> read_chain_node(serialization::schema::Reader& in,
                                                                           ChainNode onto,
                                                                           const plugin::CodecContext& context,
                                                                           serialization::schema::WalkContext& walk) {
	const serialization::schema::WalkContext::CallerScope scope{walk, context};
	if (auto read = serialization::schema::decode_record(kChainNodeDesc, &onto, in, walk); !read) {
		return std::unexpected(std::move(read.error()));
	}
	return onto;
}

} // namespace deluge::effects::schema
