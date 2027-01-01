#include "project/capture_stores.h"
#include "project/captured_versions.h"
#include "project/shared.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"

#include "model_hooks_for_tests.h"

#include <cppspec.hpp>

import std;
import deluge.project.clip_places;
import deluge.project.retains;
import deluge.project.step_retain;

using deluge::project::CapturedVersions;
using deluge::project::ClipId;
using deluge::project::ClipList;
using deluge::project::ClipPlace;
using deluge::project::ClipPlaceRecords;
using deluge::project::KitRowId;
using deluge::project::RetainCounts;
using deluge::project::Shared;
using deluge::project::StepRetain;
using deluge::project::StoreRetains;
using deluge::project::Track;
using deluge::project::TrackId;
using deluge::project::TrackRecords;

namespace {

constexpr TrackId kTrack{2};
constexpr KitRowId kRow{7};

/// @brief Records each key its table lets go of last.
struct Releases {
	std::vector<uint32_t> keys;
	void operator()(KitRowId key) { keys.push_back(std::to_underlying(key)); }
};

/// @brief A follower whose first let-go throws, as a drum's record removal can with no room left.
struct ThrowsOnce {
	bool* thrown;
	void operator()(KitRowId /*key*/) const {
		if (!*thrown) {
			*thrown = true;
			throw std::runtime_error{"no room"};
		}
	}
};

/// @return A kit track of kTrack whose rows are @p rows.
Shared<Track> kit_track(std::initializer_list<KitRowId> rows) {
	Track track{.id = kTrack, .device = {.kind = deluge::project::DeviceKind::KIT, .kit = deluge::project::Kit{}}};
	for (const KitRowId row : rows) {
		track.device.kit->rows.push_back({.id = row});
	}
	return Shared<Track>::make(std::move(track));
}

/// @return Pairs in which kTrack's kit goes from no rows to @p rows.
CapturedVersions kit_gains(std::initializer_list<KitRowId> rows) {
	CapturedVersions pairs;
	pairs.of<TrackRecords>().push_back({.key = kTrack, .before = kit_track({}), .after = kit_track(rows)});
	return pairs;
}

} // namespace

// clang-format off
describe retains("store retains that keep a step's drums, outputs and clips alive", ${
	it("retains a key until its last release", _ {
		RetainCounts<KitRowId> table;
		Releases releases;
		table.on_released(releases);
		const std::array keys{kRow, kRow};
		table.retain(keys);
		table.release(kRow);
		expect(table.retained(kRow)).to_be_true();
		table.release(kRow);
		expect(table.retained(kRow)).to_be_false();
		expect(releases.keys).to_equal(std::vector<uint32_t>{7});
	});

	it("retains all or none", _ {
		RetainCounts<KitRowId> table;
		const std::array keys{KitRowId{1}, KitRowId{2}};
		deluge::project::test::counts.fail_next_allocation = true;
		bool threw = false;
		try {
			table.retain(keys);
		} catch (const std::bad_alloc&) {
			threw = true;
		}
		deluge::project::test::counts.fail_next_allocation = false;
		expect(std::pair{threw, table.retained(KitRowId{1})}).to_equal(std::pair{true, false});
	});

	it("calls no follower for a key let go of already", _ {
		RetainCounts<KitRowId> table;
		Releases releases;
		table.on_released(releases);
		table.release(KitRowId{3});
		expect(releases.keys).to_equal(std::vector<uint32_t>{});
	});

	it("calls no follower for a key retained and then cleared", _ {
		RetainCounts<KitRowId> table;
		Releases releases;
		table.on_released(releases);
		const std::array keys{kRow};
		table.retain(keys);
		table.clear();
		table.release(kRow);
		expect(std::pair{releases.keys.size(), table.retained(kRow)}).to_equal(std::pair{std::size_t{0}, false});
	});

	it("retains the kit rows a changed track names", _ {
		StoreRetains song;
		std::optional<StepRetain> step{std::in_place, song, kit_gains({kRow})};
		expect(std::ranges::contains(step->drums(), kRow)).to_be_true();
		expect(song.drums.retained(kRow)).to_be_true();
		step.reset();
		expect(song.drums.retained(kRow)).to_be_false();
	});

	it("retains no kit rows of a track whose device the step left as it was", _ {
		StoreRetains song;
		CapturedVersions pairs;
		pairs.of<TrackRecords>().push_back({.key = kTrack, .before = kit_track({kRow}), .after = kit_track({kRow})});
		const StepRetain step{song, pairs};
		expect(song.drums.retained(kRow)).to_be_false();
	});

	it("retains a drum whose record a pair holds", _ {
		StoreRetains song;
		CapturedVersions pairs;
		pairs.of<deluge::project::DrumRecords>().push_back({.key = 9, .before = {}, .after = {}});
		const StepRetain step{song, pairs};
		expect(song.drums.retained(KitRowId{9})).to_be_true();
	});

	it("retains the output of a track made or erased", _ {
		StoreRetains song;
		CapturedVersions pairs;
		pairs.of<TrackRecords>().push_back({.key = kTrack, .before = {}, .after = kit_track({})});
		const StepRetain step{song, pairs};
		expect(std::pair{step.tracks().size(), song.tracks.retained(kTrack)})
		    .to_equal(std::pair{std::size_t{1}, true});
	});

	it("retains the clip of a place pair made or erased, and no clip a pair moves", _ {
		StoreRetains song;
		const auto place = [](uint64_t rank) {
			return Shared<ClipPlace>::make(ClipPlace{.list = ClipList::Session, .rank = rank, .track = kTrack});
		};
		CapturedVersions pairs;
		pairs.of<ClipPlaceRecords>().push_back({.key = ClipId{3}, .before = place(1), .after = {}});
		pairs.of<ClipPlaceRecords>().push_back({.key = ClipId{4}, .before = {}, .after = place(2)});
		pairs.of<ClipPlaceRecords>().push_back({.key = ClipId{5}, .before = place(1), .after = place(2)});
		const StepRetain step{song, pairs};
		expect(std::vector(std::from_range, step.clips())).to_equal(std::vector{ClipId{3}, ClipId{4}});
		expect(std::tuple{song.clips.retained(ClipId{3}), song.clips.retained(ClipId{4}), song.clips.retained(ClipId{5})})
		    .to_equal(std::tuple{true, true, false});
	});

	it("lets go of a clip when the last step naming it goes", _ {
		StoreRetains song;
		std::vector<ClipId> released;
		const auto follower = [&](ClipId key) { released.push_back(key); };
		song.clips.on_released(follower);
		CapturedVersions pairs;
		pairs.of<ClipPlaceRecords>().push_back(
		    {.key = ClipId{3}, .before = Shared<ClipPlace>::make(ClipPlace{}), .after = {}});
		std::optional<StepRetain> first{std::in_place, song, pairs};
		std::optional<StepRetain> second{std::in_place, song, pairs};
		first.reset();
		expect(released.empty()).to_be_true();
		second.reset();
		expect(released).to_equal(std::vector{ClipId{3}});
	});

	it("keeps a clip both retains name across a fold", _ {
		StoreRetains song;
		std::vector<ClipId> released;
		const auto follower = [&](ClipId key) { released.push_back(key); };
		song.clips.on_released(follower);
		CapturedVersions pairs;
		pairs.of<ClipPlaceRecords>().push_back(
		    {.key = ClipId{3}, .before = Shared<ClipPlace>::make(ClipPlace{}), .after = {}});
		StepRetain step{song, pairs};
		step.take(StepRetain{song, pairs});
		expect(std::pair{released.size(), song.clips.retained(ClipId{3})}).to_equal(std::pair{std::size_t{0}, true});
	});

	it("keeps a drum both retains name across a fold", _ {
		StoreRetains song;
		Releases releases;
		song.drums.on_released(releases);
		StepRetain step{song, kit_gains({kRow})};
		step.take(StepRetain{song, kit_gains({kRow})});
		expect(std::pair{releases.keys.size(), song.drums.retained(kRow)}).to_equal(std::pair{std::size_t{0}, true});
	});

	it("passes a follower's throw out of a fold", _ {
		StoreRetains song;
		bool thrown = false;
		const ThrowsOnce throws{&thrown};
		song.drums.on_released(throws);
		StepRetain step{song, kit_gains({kRow})};
		bool threw = false;
		try {
			step.take(StepRetain{song, kit_gains({KitRowId{8}})});
		} catch (const std::runtime_error&) {
			threw = true;
		}
		expect(std::pair{threw, song.drums.retained(KitRowId{8})}).to_equal(std::pair{true, true});
	});
});
// clang-format on

CPPSPEC_SPEC(retains)
