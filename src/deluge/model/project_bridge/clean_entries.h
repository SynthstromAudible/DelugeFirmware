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
/// @brief The clean format's plugin node entries for the app's chains and sounds, through the effects' and the classic
/// sound's schemas: the entry hooks chainCodec() and codecPlugins() give the model. Only the clean format's load and
/// save reach them, so they build into SDRAM (src/deluge/sdram_sources.txt).

#include "plugin/state_handle.h"
#include "project/fx_chain.h"
#include "serialization/schema/reader.h"
#include "serialization/schema/report.h"
#include "serialization/schema/walk_context.h"
#include "serialization/schema/writer.h"

import std.compat;

namespace deluge::bridge {

/// @brief A chain's node entries, read onto a new owner's effects as the chain codec's element decode reads an element.
/// @param in             The reader, on the entries' record.
/// @param home           Whether the chain is a clip's or the master's.
/// @param tick_magnitude The song's input tick magnitude, which the entries' sync levels are relative to.
/// @param walk           The walk, at the entries.
/// @return The chain, or why the entries could not be read and where.
[[nodiscard]] std::expected<deluge::project::FxChain, deluge::serialization::schema::LoadError>
readChainEntries(deluge::serialization::schema::Reader& in, deluge::project::ChainHome home, int32_t tick_magnitude,
                 deluge::serialization::schema::WalkContext& walk);

/// @brief Write a chain's node entries.
/// @param chain          The chain; it holds its owner's effects.
/// @param out            Where to write them: a record.
/// @param tick_magnitude The song's input tick magnitude, which the sync levels are written relative to.
void writeChainEntries(const deluge::project::FxChain& chain, deluge::serialization::schema::Writer& out,
                       int32_t tick_magnitude);

/// @brief A sound's node entries, read onto a new sound's state as the instrument codec's element decode reads one.
/// @param in             The reader, on the entries' record.
/// @param tick_magnitude The song's input tick magnitude, which the entries' sync levels are relative to.
/// @param walk           The walk, at the entries.
/// @return The sound's state, or why the entries could not be read and where.
[[nodiscard]] std::expected<deluge::plugin::StateHandle, deluge::serialization::schema::LoadError>
readInstrumentEntries(deluge::serialization::schema::Reader& in, int32_t tick_magnitude,
                      deluge::serialization::schema::WalkContext& walk);

/// @brief Write a sound's node entries.
/// @param state          The sound's state.
/// @param out            Where to write them: a record.
/// @param tick_magnitude The song's input tick magnitude, which the sync levels are written relative to.
void writeInstrumentEntries(const deluge::plugin::StateHandle& state, deluge::serialization::schema::Writer& out,
                            int32_t tick_magnitude);

} // namespace deluge::bridge
