#include "project/parts.h"
#include "project/shared.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"
#include "project/unrecorded.h"
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <utility>
#include <vector>

#include <cppspec.hpp>

using namespace deluge::project;

namespace {

/// @return A topology holding the synth tracks @p ids, in order.
Topology with_tracks(std::initializer_list<uint32_t> ids) {
	Topology t;
	for (const uint32_t id : ids) {
		(void)t.add_track(Track{.id = TrackId{id}, .device = {.kind = DeviceKind::SYNTH}, .instances = {}},
		                  deluge::project::kUnrecorded, deluge::project::kUnrecorded);
	}
	return t;
}

/// @return @p t's track ids, in order.
std::vector<uint32_t> track_ids(const Topology& t) {
	std::vector<uint32_t> ids;
	for (const Track& track : t.tracks()) {
		ids.push_back(std::to_underlying(track.id));
	}
	return ids;
}

/// @return The ids @p order names, in order.
std::vector<uint32_t> order_ids(const Shared<TrackOrder>& order) {
	std::vector<uint32_t> ids;
	for (const TrackId id : *order) {
		ids.push_back(std::to_underlying(id));
	}
	return ids;
}

} // namespace

// clang-format off
describe topology("the song's topology records", ${
	it("finds a track by id and a clip's track", _ {
		Topology t;
		(void)t.add_track(Track{.id = TrackId{7}, .device = {.kind = DeviceKind::SYNTH}, .instances = {}}, deluge::project::kUnrecorded, deluge::project::kUnrecorded);
		t.clips.emplace(ClipId{3}, TopologyClip{.id = ClipId{3}, .track = TrackId{7}});
		expect(t.track(TrackId{7}) != nullptr).to_equal(true);
		expect(t.track(TrackId{8}) == nullptr).to_equal(true);
		expect(t.track_of(ClipId{3}) == std::optional{TrackId{7}}).to_equal(true);
		expect(t.track_of(ClipId{4}).has_value()).to_equal(false);
	});

	it("a re-read equal to the records keeps every track's version", _ {
		Topology t;
		(void)t.add_track(Track{.id = TrackId{7}, .device = {.kind = DeviceKind::SYNTH}, .instances = {}}, deluge::project::kUnrecorded, deluge::project::kUnrecorded);
		(void)t.add_track(Track{.id = TrackId{9}, .device = {.kind = DeviceKind::KIT}, .instances = {}}, deluge::project::kUnrecorded, deluge::project::kUnrecorded);
		t.write_track(TrackId{9}, deluge::project::kUnrecorded).value()->instances.insert(Instance{.id = InstanceId{1}});
		const Shared<Track> seven = t.track_version(TrackId{7});
		const Shared<Track> nine = t.track_version(TrackId{9});
		Topology read;
		(void)read.add_track(*t.track(TrackId{7}), deluge::project::kUnrecorded, deluge::project::kUnrecorded);
		(void)read.add_track(*t.track(TrackId{9}), deluge::project::kUnrecorded, deluge::project::kUnrecorded);
		t.assign_lists(std::move(read));
		expect(t.track_version(TrackId{7}).get()).to_equal(seven.get());
		expect(t.track_version(TrackId{9}).get()).to_equal(nine.get());
	});

	it("a re-read that changed one track gives only that one a new version", _ {
		Topology t;
		(void)t.add_track(Track{.id = TrackId{7}, .device = {.kind = DeviceKind::SYNTH}, .instances = {}}, deluge::project::kUnrecorded, deluge::project::kUnrecorded);
		(void)t.add_track(Track{.id = TrackId{9}, .device = {.kind = DeviceKind::SYNTH}, .instances = {}}, deluge::project::kUnrecorded, deluge::project::kUnrecorded);
		const Shared<Track> seven = t.track_version(TrackId{7});
		const Shared<Track> nine = t.track_version(TrackId{9});
		Topology read;
		(void)read.add_track(*t.track(TrackId{7}), deluge::project::kUnrecorded, deluge::project::kUnrecorded);
		(void)read.add_track(Track{.id = TrackId{9}, .device = {.kind = DeviceKind::MIDI_OUT}, .instances = {}}, deluge::project::kUnrecorded, deluge::project::kUnrecorded);
		t.assign_lists(std::move(read));
		expect(t.track_version(TrackId{7}).get()).to_equal(seven.get());
		expect(t.track_version(TrackId{9}).get()).not_().to_equal(nine.get());
		expect(static_cast<int>(t.track(TrackId{9})->device.kind)).to_equal(static_cast<int>(DeviceKind::MIDI_OUT));
	});

	it("a held track version keeps its instances while the track is written", _ {
		Topology t;
		(void)t.add_track(Track{.id = TrackId{7}, .device = {.kind = DeviceKind::SYNTH}, .instances = {}}, deluge::project::kUnrecorded, deluge::project::kUnrecorded);
		const Shared<Track> held = t.track_version(TrackId{7});
		t.write_track(TrackId{7}, deluge::project::kUnrecorded).value()->instances.insert(Instance{.id = InstanceId{1}});
		expect(std::pair{held->instances.size(), t.track(TrackId{7})->instances.size()})
		    .to_equal(std::pair{std::size_t{0}, std::size_t{1}});
	});

	it("an undo of one instance's move keeps another instance moved since", _ {
		Track before{.id = TrackId{7}};
		before.instances.insert(Instance{.id = InstanceId{1}, .clip = ClipId{1}, .pos = 0, .length = 10});
		before.instances.insert(Instance{.id = InstanceId{2}, .clip = ClipId{1}, .pos = 20, .length = 10});
		Track after = before;
		after.instances.write_at(0).pos = 40; // the step moves instance 1 past instance 2
		after.instances.sort();
		Track current = after;
		current.instances.write(InstanceId{2})->length = 5; // a later step shortens instance 2
		const auto undone = restore3(before, after, current);
		expect(undone.has_value()).to_be_true();
		std::vector<std::pair<int32_t, int32_t>> got;
		for (const Instance& i : undone->instances) {
			got.emplace_back(i.pos, i.length);
		}
		expect(got).to_equal(std::vector<std::pair<int32_t, int32_t>>{{0, 10}, {20, 5}});
	});

	it("refuses an undo that would leave two instances overlapping", _ {
		Track before{.id = TrackId{7}};
		before.instances.insert(Instance{.id = InstanceId{1}, .clip = ClipId{1}, .pos = 0, .length = 10});
		Track after = before;
		after.instances.write_at(0).pos = 40;
		Track current = after;
		current.instances.insert(Instance{.id = InstanceId{2}, .clip = ClipId{1}, .pos = 5, .length = 10});
		expect(restore3(before, after, current).has_value()).to_be_false();
	});

	it("mints instance ids that never repeat", _ {
		Topology t;
		const InstanceId a = t.mint_instance();
		const InstanceId b = t.mint_instance();
		expect(a != b).to_equal(true);
	});

	it("mints note-row ids above every one it has held, across assign_lists", _ {
		Topology t;
		const NoteRowId a = t.mint_note_row();
		const NoteRowId b = t.mint_note_row();
		expect(std::to_underlying(b) > std::to_underlying(a)).to_equal(true);
		Topology other;
		for (int32_t i = 0; i < 10; i++) {
			(void)other.mint_note_row();
		}
		t.assign_lists(std::move(other));
		expect(std::to_underlying(t.mint_note_row()) > 10U).to_equal(true); // above the ten other minted
	});

	it("mints clip ids above every one it has held, noted or across assign_lists", _ {
		Topology t;
		expect(std::to_underlying(t.mint_clip())).to_equal(1U);
		expect(std::to_underlying(t.mint_clip())).to_equal(2U);
		t.note_clip_id(ClipId{7});
		expect(std::to_underlying(t.mint_clip())).to_equal(8U);
		t.note_clip_id(ClipId{3}); // below the counter: no effect
		expect(std::to_underlying(t.mint_clip())).to_equal(9U);
		Topology other;
		other.session_clips.push_back(ClipId{12});
		other.clips.emplace(ClipId{12}, TopologyClip{.id = ClipId{12}, .track = TrackId{1}});
		Topology fresh;
		fresh.assign_lists(std::move(other));
		expect(std::to_underlying(fresh.mint_clip())).to_equal(13U);
	});

	it("compares equal whatever its instance counter, and differs by any list", _ {
		Topology a;
		Topology b;
		(void)b.mint_instance();
		expect(a == b).to_equal(true);
		a.session_clips.push_back(ClipId{1});
		expect(a == b).to_equal(false);
	});

	it("adds a track at a place and the order names it there", _ {
		Topology t = with_tracks({1, 2, 3});
		(void)t.add_track(Track{.id = TrackId{9}, .device = {.kind = DeviceKind::SYNTH}, .instances = {}}, 1, deluge::project::kUnrecorded, deluge::project::kUnrecorded);
		expect(order_ids(t.order_version())).to_equal(std::vector<uint32_t>{1, 9, 2, 3});
		expect(track_ids(t)).to_equal(std::vector<uint32_t>{1, 9, 2, 3});
	});

	it("restores an order taken before a remove", _ {
		Topology t = with_tracks({1, 2, 3});
		const Shared<TrackOrder> order = t.order_version();
		const Shared<Track> two = t.track_version(TrackId{2});
		t.remove_track(TrackId{2}, deluge::project::kUnrecorded, deluge::project::kUnrecorded);
		expect(track_ids(t)).to_equal(std::vector<uint32_t>{1, 3});
		t.restore_track(TrackId{2}, two, deluge::project::kUnrecorded);
		t.restore_order(order, deluge::project::kUnrecorded);
		expect(track_ids(t)).to_equal(std::vector<uint32_t>{1, 2, 3});
		expect(order_ids(t.order_version())).to_equal(std::vector<uint32_t>{1, 2, 3});
	});

	it("moves a track to a place", _ {
		Topology t = with_tracks({1, 2, 3});
		t.move_track(TrackId{3}, 0, deluge::project::kUnrecorded);
		expect(track_ids(t)).to_equal(std::vector<uint32_t>{3, 1, 2});
		expect(order_ids(t.order_version())).to_equal(std::vector<uint32_t>{3, 1, 2});
	});

	it("keeps a track an order omits last, in its place among the others", _ {
		Topology t = with_tracks({1, 2});
		const Shared<TrackOrder> order = t.order_version();
		(void)t.add_track(Track{.id = TrackId{5}, .device = {.kind = DeviceKind::SYNTH}, .instances = {}}, 0, deluge::project::kUnrecorded, deluge::project::kUnrecorded);
		t.restore_order(order, deluge::project::kUnrecorded);
		expect(track_ids(t)).to_equal(std::vector<uint32_t>{1, 2, 5});
	});

	it("holds a kit's rows in order", _ {
		Device kit{.kind = DeviceKind::KIT, .kit = Kit{}};
		kit.kit->rows.push_back(KitRow{.id = KitRowId{5}});
		kit.kit->rows.push_back(KitRow{.id = KitRowId{2}});
		expect(kit.kit->rows[0].id == KitRowId{5}).to_equal(true);
		expect(kit.kit->rows[1].id == KitRowId{2}).to_equal(true);
	});
});
// clang-format on

CPPSPEC_SPEC(topology)
