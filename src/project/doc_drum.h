/*
 * Copyright © 2024 Synthstrom Audible Limited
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

#include "project/arp_record.h"
#include "project/controller_mapping.h"
#include "project/drum_type.h"
#include "project/instrument_slot.h"
#include "project/parts.h"
#include "serialization/schema/extras.h"
import std.compat;

namespace deluge::project {

/// @brief A drum's identity: what it plays, where, and its name and preset folder.
struct DrumIdentity {
	DrumType drum_type{DrumType::SOUND};
	/// The non-audio kinds' MIDI or gate channel; 0 for SOUND.
	uint8_t channel{0};
	/// A MIDI drum's note; 0 for every other kind.
	uint8_t note{0};
	/// The drum's name, the only store for it: read and written through Drum::name() / setName(), seeded in
	/// Song::adoptDrum.
	std::string name;
	/// A sound kit row's preset folder: where its preset came from, and where it is saved to by default.
	std::string path;
	bool operator==(const DrumIdentity&) const = default;
};

/// @brief The DOM-owned record for one engine Drum, in shared parts (parts.h): a copy shares every part, a write
/// copies only the part it changes, and an undo puts back the parts its step changed.
///
/// Kept in `DrumStructure` keyed by the drum's durable `Drum::id()`. Engine-light: no engine includes.
struct DocDrum {
	Part<DrumIdentity> identity;
	/// The instrument a sound kit row plays; absent for every other kind.
	Part<std::optional<InstrumentSlot>> instrument;
	/// A sound kit row's mod knobs and learned MIDI knobs, each pointed at a param of its instrument.
	Part<std::vector<ControllerMapping>> controls;
	/// The row's arp, its lane's note device; absent until the row has one recorded.
	Part<std::optional<ArpRecord>> arp;
	/// Keys a document held here that this firmware does not know, written back unchanged.
	Part<serialization::schema::Extras> extras;

	/// @return A record holding @p identity and default parts.
	[[nodiscard]] static DocDrum with_identity(DrumIdentity identity) {
		return DocDrum{.identity = Part<DrumIdentity>{std::move(identity)}};
	}

	auto parts() { return std::tie(identity, instrument, controls, arp, extras); }
	[[nodiscard]] auto parts() const { return std::tie(identity, instrument, controls, arp, extras); }

	/// @return The heap the record holds beyond its own bytes: its strings, its instrument, its controls and what its
	///         arp generated.
	[[nodiscard]] std::size_t heap_bytes() const noexcept {
		std::size_t bytes =
		    identity->name.capacity() + identity->path.capacity() + controls->capacity() * sizeof(ControllerMapping);
		if (instrument) {
			bytes += sizeof(InstrumentSlot) + instrument->heap_bytes();
		}
		if (arp && arp->generated.has_value()) {
			bytes += sizeof(*arp->generated);
		}
		return bytes;
	}

	/// Equal when every part's payload is.
	bool operator==(const DocDrum&) const = default;
};

static_assert(parts_cover<DocDrum>(), "every member of DocDrum is in its parts()");

} // namespace deluge::project
