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

#include "instruments/classic/schema/sound.h"

#include "instruments/classic/sound_state.h"
#include "plugin/plugin.h"
#include "serialization/schema/reader.h"
#include "serialization/schema/report.h"
#include "serialization/schema/traversal.h"
#include "serialization/schema/walk_context.h"
#include "serialization/schema/writer.h"

import std.compat;

namespace deluge::instruments::classic::schema {

void write_sound_node(const SoundState& sound, serialization::schema::Writer& out,
                      const plugin::CodecContext& context) {
	const serialization::schema::WalkContext walk{context};
	serialization::schema::encode_record(kSoundStateDesc, &sound, out, walk);
}

std::expected<SoundState, serialization::schema::LoadError> read_sound_node(serialization::schema::Reader& in,
                                                                            SoundState onto,
                                                                            const plugin::CodecContext& context,
                                                                            serialization::schema::WalkContext& walk) {
	const serialization::schema::WalkContext::CallerScope scope{walk, context};
	if (auto read = serialization::schema::decode_record(kSoundStateDesc, &onto, in, walk); !read) {
		return std::unexpected(std::move(read.error()));
	}
	return onto;
}

} // namespace deluge::instruments::classic::schema
