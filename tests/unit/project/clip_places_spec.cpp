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

#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

#include <cppspec.hpp>

import deluge.project.clip_places;

using deluge::project::ClipId;
using deluge::project::ClipList;
using deluge::project::ClipPlace;
using deluge::project::ClipPlaces;
using deluge::project::kRankBase;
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

/// Each clip a run of writes noted, with the version it held before the first, as a step's transaction keeps them.
struct NotedBefore {
	std::vector<std::pair<ClipId, Shared<ClipPlace>>> before;
	static void note(const ClipId& clip, const Shared<ClipPlace>& was, void* into) {
		auto& held = static_cast<NotedBefore*>(into)->before;
		if (std::ranges::find(held, clip, &std::pair<ClipId, Shared<ClipPlace>>::first) == held.end()) {
			held.emplace_back(clip, was);
		}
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
		places.place(clip(1), ClipList::Session, 0, kTrack, kUnrecorded);
		places.place(clip(2), ClipList::Session, 1, kTrack, kUnrecorded);
		places.place(clip(3), ClipList::Session, 1, kTrack, kUnrecorded);
		expect(ids(places.session())).to_equal(std::vector{clip(1), clip(3), clip(2)});
	});

	it("keeps the two lists apart", _ {
		ClipPlaces places;
		places.place(clip(1), ClipList::Session, 0, kTrack, kUnrecorded);
		places.place(clip(2), ClipList::ArrangementOnly, 0, kTrack, kUnrecorded);
		expect(std::pair{ids(places.session()), ids(places.arrangement_only())})
		    .to_equal(std::pair{std::vector{clip(1)}, std::vector{clip(2)}});
	});

	it("writes only the clip it places", _ {
		ClipPlaces places;
		for (uint32_t id = 1; id <= 3; ++id) {
			places.place(clip(id), ClipList::Session, static_cast<int32_t>(id), kTrack, kUnrecorded);
		}
		Noted noted;
		places.place(clip(4), ClipList::Session, 1, kTrack, noted.sink());
		expect(noted.clips).to_equal(std::vector{clip(4)});
	});

	it("respaces a list with no gap left, keeping its order", _ {
		ClipPlaces places;
		Noted noted;
		for (uint32_t id = 1; id <= 40; ++id) {
			places.place(clip(id), ClipList::Session, 1, kTrack, noted.sink());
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

	it("puts a respacing run of writes back by the versions it noted", _ {
		ClipPlaces places;
		places.place(clip(1), ClipList::Session, 0, kTrack, kUnrecorded);
		places.place(clip(2), ClipList::Session, 1, kTrack, kUnrecorded);
		NotedBefore noted;
		for (uint32_t id = 3; id <= 42; ++id) {
			places.place(clip(id), ClipList::Session, 1, kTrack, noted.sink());
		}
		expect(places.respaced()).to_be_greater_than(0U);
		// the respace's moves of the two clips there before are noted, so their versions put the order back
		expect(std::ranges::contains(noted.before, clip(2), &std::pair<ClipId, Shared<ClipPlace>>::first)).to_be_true();
		for (const auto& [id, was] : noted.before) {
			places.restore(id, was, kUnrecorded);
		}
		expect(ids(places.session())).to_equal(std::vector{clip(1), clip(2)});
	});

	it("places clip after clip at either end with no respace", _ {
		ClipPlaces places;
		for (uint32_t id = 1; id <= 200; ++id) {
			places.place(clip(id), ClipList::ArrangementOnly, 0, kTrack, kUnrecorded);
			places.place(clip(1000 + id), ClipList::ArrangementOnly, 1 << 20, kTrack, kUnrecorded);
		}
		expect(std::pair{places.respaced(), places.arrangement_only().front()}).to_equal(std::pair{0U, clip(200)});
		expect(places.arrangement_only().back()).to_equal(clip(1200));
	});

	it("restores a place erased", _ {
		ClipPlaces places;
		places.place(clip(1), ClipList::Session, 0, kTrack, kUnrecorded);
		places.place(clip(2), ClipList::Session, 1, kTrack, kUnrecorded);
		places.place(clip(3), ClipList::Session, 2, kTrack, kUnrecorded);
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
		places.adopt_loaded(session, arrangement, [](ClipId) { return kTrack; }, kUnrecorded);
		std::vector<uint64_t> ranks;
		for (const ClipId id : places.session()) {
			ranks.push_back(places.find(id)->rank);
		}
		expect(ranks).to_equal(std::vector<uint64_t>{kRankBase, kRankBase + kRankSpacing, kRankBase + (kRankSpacing * 2)});
		expect(ids(places.arrangement_only())).to_equal(arrangement);
	});

	it("moves a clip between lists by one place write", _ {
		ClipPlaces places;
		places.place(clip(1), ClipList::Session, 0, kTrack, kUnrecorded);
		places.place(clip(2), ClipList::Session, 1, kTrack, kUnrecorded);
		Noted noted;
		places.place(clip(1), ClipList::ArrangementOnly, 0, kTrack, noted.sink());
		expect(std::pair{ids(places.session()), ids(places.arrangement_only())})
		    .to_equal(std::pair{std::vector{clip(2)}, std::vector{clip(1)}});
		expect(noted.clips).to_equal(std::vector{clip(1)});
	});

	it("names each clip written once, and a restore's, through take_written", _ {
		ClipPlaces places;
		expect(places.take_written().empty()).to_be_true();
		places.place(clip(2), ClipList::Session, 0, kTrack, kUnrecorded);
		places.place(clip(1), ClipList::Session, 0, kTrack, kUnrecorded);
		places.set_track(clip(2), TrackId{9}, kUnrecorded);
		expect(std::vector(std::from_range, places.take_written())).to_equal(std::vector{clip(1), clip(2)});
		expect(places.take_written().empty()).to_be_true();
		places.restore(clip(1), Shared<ClipPlace>{}, kUnrecorded);
		expect(std::vector(std::from_range, places.take_written())).to_equal(std::vector{clip(1)});
	});

	it("finds a clip's track and its index in its list", _ {
		ClipPlaces places;
		places.place(clip(1), ClipList::Session, 0, kTrack, kUnrecorded);
		places.place(clip(2), ClipList::Session, 1, TrackId{9}, kUnrecorded);
		places.set_track(clip(2), TrackId{11}, kUnrecorded);
		expect(std::pair{places.track_of(clip(2)), places.index_of(clip(2))})
		    .to_equal(std::pair{std::optional{TrackId{11}}, std::optional{int32_t{1}}});
	});
});
// clang-format on

CPPSPEC_SPEC(clip_places)
