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

#include "project/shared.h"
#include "project/topology/ids.h"
#include "project/unrecorded.h"

#include <cstdint>
#include <vector>

#include <cppspec.hpp>

import deluge.project.clip_places;

using deluge::project::ClipId;
using deluge::project::ClipList;
using deluge::project::ClipPlace;
using deluge::project::ClipPlaces;
using deluge::project::kRankSpacing;
using deluge::project::kUnrecorded;
using deluge::project::Shared;
using deluge::project::TrackId;

namespace {

constexpr TrackId kTrack{4};

// cppspec spells its spec context `context`: the sink's field of that name is reached with it set aside
#pragma push_macro("context")
#undef context

/// The clips a write noted, in the order it noted them.
struct Noted {
	std::vector<ClipId> clips;
	static void note(const ClipId& clip, const Shared<ClipPlace>& /*before*/, void* into) {
		static_cast<Noted*>(into)->clips.push_back(clip);
	}
	[[nodiscard]] ClipPlaces::Noted sink() { return {.note = &note, .context = this}; }
};

#pragma pop_macro("context")

[[nodiscard]] std::vector<ClipId> ids(std::span<const ClipId> list) {
	return {list.begin(), list.end()};
}

[[nodiscard]] ClipId clip(uint32_t id) {
	return ClipId{id};
}

} // namespace

// clang-format off
describe clip_places("a clip's place as a record of its own", ${
	it("lists clips by rank", _ {
		ClipPlaces places;
		places.place(clip(1), ClipList::Session, 0, kTrack, 0, kUnrecorded);
		places.place(clip(2), ClipList::Session, 1, kTrack, 0, kUnrecorded);
		places.place(clip(3), ClipList::Session, 1, kTrack, 0, kUnrecorded);
		expect(ids(places.session())).to_equal(std::vector{clip(1), clip(3), clip(2)});
	});

	it("keeps the two lists apart", _ {
		ClipPlaces places;
		places.place(clip(1), ClipList::Session, 0, kTrack, 0, kUnrecorded);
		places.place(clip(2), ClipList::ArrangementOnly, 0, kTrack, 0, kUnrecorded);
		expect(std::pair{ids(places.session()), ids(places.arrangement_only())})
		    .to_equal(std::pair{std::vector{clip(1)}, std::vector{clip(2)}});
	});

	it("writes only the clip it places", _ {
		ClipPlaces places;
		for (uint32_t id = 1; id <= 3; ++id) {
			places.place(clip(id), ClipList::Session, static_cast<int32_t>(id), kTrack, 0, kUnrecorded);
		}
		Noted noted;
		places.place(clip(4), ClipList::Session, 1, kTrack, 0, noted.sink());
		expect(noted.clips).to_equal(std::vector{clip(4)});
	});

	it("respaces a list with no gap left, keeping its order", _ {
		ClipPlaces places;
		Noted noted;
		for (uint32_t id = 1; id <= 40; ++id) {
			places.place(clip(id), ClipList::Session, 1, kTrack, 0, noted.sink());
		}
		std::vector<ClipId> wanted{clip(1)};
		for (uint32_t id = 40; id >= 2; --id) {
			wanted.push_back(clip(id));
		}
		expect(ids(places.session())).to_equal(wanted);
		expect(places.respaced()).to_be_greater_than(0U);
		// a respace notes each clip it moves besides the one placed
		expect(noted.clips.size()).to_be_greater_than(40UZ);
	});

	it("restores a place erased", _ {
		ClipPlaces places;
		places.place(clip(1), ClipList::Session, 0, kTrack, 0, kUnrecorded);
		places.place(clip(2), ClipList::Session, 1, kTrack, 0, kUnrecorded);
		places.place(clip(3), ClipList::Session, 2, kTrack, 0, kUnrecorded);
		const Shared<ClipPlace> was = places.version(clip(2));
		places.erase(clip(2), kUnrecorded);
		expect(places.holds(clip(2))).to_be_false();
		places.restore(clip(2), was, kUnrecorded);
		expect(ids(places.session())).to_equal(std::vector{clip(1), clip(2), clip(3)});
	});

	it("adopts a loaded list unnoted, ranks spaced", _ {
		ClipPlaces places;
		const std::vector<ClipId> session{clip(5), clip(6), clip(7)};
		const std::vector<ClipId> arrangement{clip(8)};
		places.adopt_loaded(session, arrangement, [](ClipId) { return kTrack; },
		                    [](ClipId id) { return static_cast<uint8_t>(id == clip(6) ? 2 : 0); }, kUnrecorded);
		std::vector<uint64_t> ranks;
		for (const ClipId id : places.session()) {
			ranks.push_back(places.find(id)->rank);
		}
		expect(ranks).to_equal(std::vector<uint64_t>{kRankSpacing, kRankSpacing * 2, kRankSpacing * 3});
		expect(places.find(clip(6))->launch_macros).to_equal(uint8_t{2});
		expect(ids(places.arrangement_only())).to_equal(arrangement);
	});

	it("moves a clip between lists by one place write", _ {
		ClipPlaces places;
		places.place(clip(1), ClipList::Session, 0, kTrack, 0, kUnrecorded);
		places.place(clip(2), ClipList::Session, 1, kTrack, 0, kUnrecorded);
		Noted noted;
		places.place(clip(1), ClipList::ArrangementOnly, 0, kTrack, 0, noted.sink());
		expect(std::pair{ids(places.session()), ids(places.arrangement_only())})
		    .to_equal(std::pair{std::vector{clip(2)}, std::vector{clip(1)}});
		expect(noted.clips).to_equal(std::vector{clip(1)});
	});

	it("names each clip written once, and a restore's, through take_written", _ {
		ClipPlaces places;
		expect(places.take_written().empty()).to_be_true();
		places.place(clip(2), ClipList::Session, 0, kTrack, 0, kUnrecorded);
		places.place(clip(1), ClipList::Session, 0, kTrack, 0, kUnrecorded);
		places.set_track(clip(2), TrackId{9}, kUnrecorded);
		expect(std::vector(std::from_range, places.take_written())).to_equal(std::vector{clip(1), clip(2)});
		expect(places.take_written().empty()).to_be_true();
		places.restore(clip(1), Shared<ClipPlace>{}, kUnrecorded);
		expect(std::vector(std::from_range, places.take_written())).to_equal(std::vector{clip(1)});
	});

	it("finds a clip's track and its index in its list", _ {
		ClipPlaces places;
		places.place(clip(1), ClipList::Session, 0, kTrack, 0, kUnrecorded);
		places.place(clip(2), ClipList::Session, 1, TrackId{9}, 0, kUnrecorded);
		places.set_track(clip(2), TrackId{11}, kUnrecorded);
		expect(std::pair{places.track_of(clip(2)), places.index_of(clip(2))})
		    .to_equal(std::pair{std::optional{TrackId{11}}, std::optional{int32_t{1}}});
	});
});
// clang-format on

CPPSPEC_SPEC(clip_places)
