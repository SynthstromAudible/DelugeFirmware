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
// A publish reads its collection once: one row per stored lane, sorted by key, each with its baseline. The snapshot
// built from the rows is the one the separate lane and base walks build, and shares each lane the old one holds
// unchanged.

#include "definitions_cxx.hpp"
#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/edits/edit_cable.h"
#include "model/song/song.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/lane_snapshot.h"
#include "modulation/params/param.h"
#include "modulation/params/param_collection_summary.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable_set.h"
#include "project/edit_guard.h"
#include "project/lane_write_scope.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/param_edit.h"
#include "project/param_layers.h"
#include "support/current_song.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <tuple>
#include <vector>

#include "support/song_fixture.h"

#include "cppspec.hpp"

using namespace deluge::ui::scenes;
namespace modulation = deluge::modulation;
using modulation::LaneRow;
using modulation::LaneSnapshot;

namespace {

std::vector<LaneRow> rows_of(ParamCollection& collection) {
	std::vector<LaneRow> rows;
	modulation::gatherRows(collection, rows);
	return rows;
}

std::vector<int32_t> keys_of(const std::vector<LaneRow>& rows) {
	std::vector<int32_t> keys;
	for (const LaneRow& row : rows) {
		keys.push_back(row.key);
	}
	return keys;
}

std::vector<int32_t> sorted(std::vector<int32_t> keys) {
	std::ranges::sort(keys);
	return keys;
}

/// The keys @p collection's stored-lane walk visits, in its order.
std::vector<int32_t> walk_order(ParamCollection& collection) {
	std::vector<int32_t> keys;
	collection.forEachStoredLane([&](int32_t key, const deluge::project::DocAutoParam&) { keys.push_back(key); });
	return keys;
}

/// The snapshot the separate lane and base walks build over @p collection, sharing what @p old holds unchanged.
LaneSnapshot* walked_snapshot(ParamCollection& collection, const LaneSnapshot* old) {
	return modulation::buildSnapshot([&](modulation::LaneVisit visit) { collection.forEachLane(visit); },
	                                 [&](modulation::BaseVisit visit) { collection.forEachBase(visit); }, old,
	                                 collection.cableStructure(), collection.paramRange());
}

LaneSnapshot* rows_snapshot(ParamCollection& collection, const LaneSnapshot* old) {
	const std::vector<LaneRow> rows = rows_of(collection);
	return modulation::buildSnapshot(rows, old, collection.cableStructure(), collection.paramRange());
}

/// A cable from @p source to @p destination on the fixture's synth clip, by the recorded path.
void add_cable(spec::SongFixture& f, PatchSource source, uint8_t destination) {
	const deluge::project::OwnerId owner = deluge::project::OwnerId::instrument(f.clip->output->id().value_or(0));
	deluge::edits::EditCable add =
	    deluge::edits::EditCable::add({.owner = owner, .clip_id = f.clip->id()},
		                              {source, deluge::instruments::classic::patch::CableTarget::param(destination),
		                               deluge::instruments::classic::patch::CablePolarity::Bipolar});
	deluge::edits::Context ctx{*f.song, f.song->project};
	(void)deluge::edits::apply(ctx, add);
}

int32_t cable_key(PatchSource source, uint8_t destination) {
	return PatchCableSet::getParamId(deluge::instruments::classic::patch::CableTarget::param(destination), source);
}

/// Two cables on the fixture's synth clip, the higher key added first.
void add_cables_higher_key_first(spec::SongFixture& f) {
	const uint8_t pan = static_cast<uint8_t>(deluge::modulation::params::LOCAL_PAN);
	const uint8_t pitch = static_cast<uint8_t>(deluge::modulation::params::LOCAL_PITCH_ADJUST);
	const bool panFirst = cable_key(PatchSource::Random, pan) > cable_key(PatchSource::Random, pitch);
	add_cable(f, PatchSource::Random, panFirst ? pan : pitch);
	add_cable(f, PatchSource::Random, panFirst ? pitch : pan);
}

/// An automated lane on @p set's param @p param.
void automate(PatchedParamSet& set, int32_t param) {
	const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh};
	const deluge::project::EditGuard guard{deluge::project::ModelEdit::NodeKernel};
	(void)deluge::project::setNodeAtPos(deluge::project::LaneFrame{}, *set.docForParam(param), 96, 1 << 28, false);
}

/// @p built holds what @p walked holds, base by base and entry by entry, and shares @p walked's lanes.
void expect_same_snapshot(auto& self, const LaneSnapshot& built, const LaneSnapshot& walked) {
	expect(built.baseCount).to_equal(walked.baseCount);
	expect(built.count).to_equal(walked.count);
	if (built.baseCount == walked.baseCount) {
		for (size_t i = 0; i < walked.bases().size(); i++) {
			expect(built.bases()[i].key).to_equal(walked.bases()[i].key);
			expect(built.bases()[i].clip_offset()).to_equal(walked.bases()[i].clip_offset());
			expect(built.bases()[i].baseline).to_equal(walked.bases()[i].baseline);
		}
	}
	if (built.count == walked.count) {
		for (size_t i = 0; i < walked.entries().size(); i++) {
			expect(built.entries()[i].key).to_equal(walked.entries()[i].key);
			expect(built.entries()[i].lane).to_equal(walked.entries()[i].lane);
		}
	}
}

constexpr int32_t kAutomatedParam = 0;
constexpr int32_t kEditedParam = 1;

} // namespace

// clang-format off
describe lane_rows("a publish built from one read of its collection", ${
	it("gives one row per stored lane, sorted by key, each with its baseline", _ {
		spec::SongFixture f = spec::make_synth_song();
		PatchedParamSet& set = *f.clip->paramManager.getPatchedParamSet();
		const std::vector<LaneRow> rows = rows_of(set);
		expect(rows.size()).to_be_greater_than(0u);
		expect(keys_of(rows)).to_equal(sorted(keys_of(rows)));
		for (const LaneRow& row : rows) {
			expect(row.lane).to_equal(set.readDocParamForKey(row.key));
			expect(row.baseline).to_equal(set.baselineOf(row.key));
		}
	});

	it("sorts a cable set's rows by key, whatever order its cables were added in", _ {
		spec::SongFixture f = spec::make_synth_song();
		add_cables_higher_key_first(f);
		PatchCableSet& cables = *f.clip->paramManager.getPatchCableSet();
		// The walk itself comes in cable order, not key order: the rows are what sort them
		const std::vector<int32_t> walked = walk_order(cables);
		expect(walked).not_().to_equal(sorted(walked));
		const std::vector<LaneRow> rows = rows_of(cables);
		expect(rows.size()).to_equal(static_cast<size_t>(cables.numPatchCables));
		expect(keys_of(rows)).to_equal(sorted(walked));
	});

	it("builds the snapshot the separate lane and base walks build", _ {
		spec::SongFixture f = spec::make_synth_song();
		PatchedParamSet& set = *f.clip->paramManager.getPatchedParamSet();
		automate(set, kAutomatedParam);
		LaneSnapshot* walked = walked_snapshot(set, nullptr);
		LaneSnapshot* built = rows_snapshot(set, walked); // shares every lane, all unchanged
		expect_same_snapshot(self, *built, *walked);
		modulation::discardSnapshot(built);
		modulation::discardSnapshot(walked);
	});

	it("builds a cable set's snapshot as the separate walks build it, out of cable order", _ {
		spec::SongFixture f = spec::make_synth_song();
		add_cables_higher_key_first(f);
		PatchCableSet& cables = *f.clip->paramManager.getPatchCableSet();
		LaneSnapshot* walked = walked_snapshot(cables, nullptr);
		LaneSnapshot* built = rows_snapshot(cables, walked);
		expect_same_snapshot(self, *built, *walked);
		modulation::discardSnapshot(built);
		modulation::discardSnapshot(walked);
	});

	it("leaves an unchanged collection's snapshot in place when the song publishes again", _ {
		spec::SongFixture f = spec::make_synth_song();
		deluge::test::make_current(nullptr); // a song not yet current, as a load's before its swap
		PatchedParamSet& set = *f.clip->paramManager.getPatchedParamSet();
		automate(set, kAutomatedParam);
		add_cables_higher_key_first(f);
		PatchCableSet& cables = *f.clip->paramManager.getPatchCableSet();
		expect(modulation::publishSongLanes(*f.song)).to_be_true();
		expect(modulation::checkPublished(*f.song)).to_equal(0);
		const LaneSnapshot* setSnapshot = set.newest();
		const LaneSnapshot* cableSnapshot = cables.newest();
		const uint32_t setPublications = set.publications();
		const uint32_t cablePublications = cables.publications();
		expect(setSnapshot->count).to_be_greater_than(0u); // the automated lane is an entry the compare walks
		expect(modulation::publishSongLanes(*f.song)).to_be_true();
		expect(set.newest()).to_equal(setSnapshot);
		expect(cables.newest()).to_equal(cableSnapshot);
		expect(set.publications()).to_equal(setPublications);
		expect(cables.publications()).to_equal(cablePublications);
	});

	it("shares an unchanged automated lane when another param's base moves", _ {
		ParamCollectionSummary summary{};
		PatchedParamSet set{&summary};
		automate(set, kAutomatedParam);
		LaneSnapshot* old = rows_snapshot(set, nullptr);
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh};
			const deluge::project::EditGuard guard{deluge::project::ModelEdit::ParamStore};
			deluge::project::set_base(*set.docForParam(kEditedParam), 0, 12345);
		}
		LaneSnapshot* next = rows_snapshot(set, old);
		expect(next->find(kAutomatedParam)).to_equal(old->find(kAutomatedParam));
		modulation::discardSnapshot(next);
		modulation::discardSnapshot(old);
	});

	it("publishes a fresh song so that every snapshot matches its model", _ {
		spec::SongFixture f = spec::make_synth_song();
		deluge::test::make_current(nullptr); // a song not yet current, as a load's before its swap
		uint32_t collections = 0;
		expect(modulation::publishSongLanes(*f.song, collections)).to_be_true();
		expect(collections).to_be_greater_than(0u);
		expect(modulation::checkPublished(*f.song)).to_equal(0);
		PatchedParamSet& set = *f.clip->paramManager.getPatchedParamSet();
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh};
			const deluge::project::EditGuard guard{deluge::project::ModelEdit::ParamStore};
			deluge::project::set_base(*set.docForParam(kEditedParam), 0, 12345);
		}
		expect(modulation::checkPublished(*f.song)).to_equal(1);
		expect(modulation::publishSongLanes(*f.song)).to_be_true();
		expect(modulation::checkPublished(*f.song)).to_equal(0);
	});

	it("gives a set with no model rows at baseline 0", _ {
		ParamCollectionSummary summary{};
		PatchedParamSet set{&summary};
		(void)set.docForParam(0);
		const std::vector<LaneRow> rows = rows_of(set);
		expect(rows.size()).to_be_greater_than(0u);
		for (const LaneRow& row : rows) {
			expect(row.baseline).to_equal(0);
		}
	});
	it("frees a lane three snapshots share with the last of them, whichever order they go in", _ {
		ParamCollectionSummary summary{};
		PatchedParamSet set{&summary};
		automate(set, kAutomatedParam);
		const uint32_t bytes = modulation::publishedBytes.load();
		for (const std::array<int, 3> order : {std::array{0, 1, 2}, std::array{2, 1, 0}, std::array{1, 0, 2}}) {
			std::array<LaneSnapshot*, 3> snapshots{};
			snapshots[0] = rows_snapshot(set, nullptr);
			snapshots[1] = rows_snapshot(set, snapshots[0]); // shares the lane
			snapshots[2] = rows_snapshot(set, snapshots[1]); // shares it again
			const modulation::PublishedLane* lane = snapshots[0]->find(kAutomatedParam);
			const std::tuple shared{snapshots[1]->find(kAutomatedParam) == lane, snapshots[2]->find(kAutomatedParam) == lane, lane->holders()};
			modulation::discardSnapshot(snapshots[order[0]]);
			modulation::discardSnapshot(snapshots[order[1]]);
			const modulation::PublishedLane* left = snapshots[order[2]]->find(kAutomatedParam);
			const std::tuple after_two{left == lane, left->holders()};
			modulation::discardSnapshot(snapshots[order[2]]);
			expect(std::tuple{shared, after_two}).to_equal(std::tuple{std::tuple{true, true, uint32_t{3}}, std::tuple{true, uint32_t{1}}});
		}
		expect(modulation::publishedBytes.load()).to_equal(bytes);
	});

	it("frees a changed lane with its snapshot, keeping the lane the next snapshot shares", _ {
		ParamCollectionSummary summary{};
		PatchedParamSet set{&summary};
		automate(set, kAutomatedParam);
		automate(set, kEditedParam);
		const uint32_t bytes = modulation::publishedBytes.load();
		LaneSnapshot* old = rows_snapshot(set, nullptr);
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh};
			const deluge::project::EditGuard guard{deluge::project::ModelEdit::NodeKernel};
			(void)deluge::project::setNodeAtPos(deluge::project::LaneFrame{}, *set.docForParam(kEditedParam), 192, 1 << 27, false);
		}
		LaneSnapshot* next = rows_snapshot(set, old);
		const std::tuple holders{next->find(kAutomatedParam)->holders(), next->find(kEditedParam)->holders()};
		modulation::discardSnapshot(old);
		const std::tuple kept{next->find(kAutomatedParam)->holders(), next->find(kEditedParam)->holders()};
		modulation::discardSnapshot(next);
		expect(std::tuple{holders, kept, modulation::publishedBytes.load() == bytes})
		    .to_equal(std::tuple{std::tuple{uint32_t{2}, uint32_t{1}}, std::tuple{uint32_t{1}, uint32_t{1}}, true});
	});
});
// clang-format on

CPPSPEC_SPEC(lane_rows)
