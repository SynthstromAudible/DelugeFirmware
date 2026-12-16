#include "project/track_link.h"

#include "project/doc_output.h"
#include "project/param_address.h"
#include "project/song.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"

#include <algorithm>
#include <cstdint>
#include <optional>

namespace deluge::project {

namespace {

/// The id of the output whose track holds @p owner, or none.
std::optional<uint32_t> output_of(const Song& song, const OwnerId& owner) {
	switch (owner.kind) {
	case OwnerId::Kind::INSTRUMENT:
		return owner.id;
	case OwnerId::Kind::CLIP:
		if (const std::optional<TrackId> track = song.topology.track_of(ClipId{owner.id})) {
			return static_cast<uint32_t>(*track);
		}
		return std::nullopt;
	case OwnerId::Kind::DRUM:
		for (const Track& track : song.topology.tracks()) {
			if (track.device.kit && std::ranges::contains(track.device.kit->rows, KitRowId{owner.id}, &KitRow::id)) {
				return static_cast<uint32_t>(track.id);
			}
		}
		return std::nullopt;
	case OwnerId::Kind::SONG:
	case OwnerId::Kind::NOTE_ROW:
		return std::nullopt;
	}
	return std::nullopt;
}

} // namespace

bool track_link(const Song& song, const OwnerId& owner) {
	const std::optional<uint32_t> output = output_of(song, owner);
	const DocOutput* record = output ? song.output_structure.find(*output) : nullptr;
	return record != nullptr && record->track_link;
}

} // namespace deluge::project
