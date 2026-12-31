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
// A collection's stored-lane and base walks visit what reading it key by key finds: each lane the store holds, with
// the baseline its owner's table gives it (a param's, a cable's route amount, a CC's), or 0 with no model.

#include "definitions_cxx.hpp"
#include "model/baselines.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/edits/edit_cable.h"
#include "model/edits/write_recorder.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/patch_cable_words.h"
#include "model/song/song.h"
#include "modulation/midi/midi_param_collection.h"
#include "modulation/params/param.h"
#include "modulation/params/param_collection_summary.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable_set.h"
#include "plugin/types/param.h"
#include "project/baselines.h"
#include "project/capture_stores.h"
#include "project/lane_write_scope.h"
#include "project/param_address.h"

#include <cstdint>
#include <optional>
#include <tuple>
#include <vector>

#include "support/song_fixture.h"

#include "cppspec.hpp"

using namespace deluge::ui::scenes;

namespace {

using Base = std::tuple<int32_t, int64_t, int32_t>;

std::vector<Base> walked_bases(ParamCollection& collection) {
	std::vector<Base> bases;
	collection.forEachBase(
	    [&](int32_t key, int64_t clip_offset, int32_t baseline) { bases.emplace_back(key, clip_offset, baseline); });
	return bases;
}

/// What reading @p collection key by key finds, for each of @p keys, in that order.
std::vector<Base> per_key_bases(ParamCollection& collection, const std::vector<int32_t>& keys) {
	std::vector<Base> bases;
	for (const int32_t key : keys) {
		if (const deluge::project::DocAutoParam* lane = collection.readDocParamForKey(key)) {
			bases.emplace_back(key, lane->clip_offset, collection.baselineOf(key));
		}
	}
	return bases;
}

std::vector<int32_t> param_keys(ParamSet& set) {
	std::vector<int32_t> keys;
	for (int32_t p = 0; p < set.getNumParams(); p++) {
		keys.push_back(p);
	}
	return keys;
}

std::vector<int32_t> cable_keys(PatchCableSet& cables) {
	std::vector<int32_t> keys;
	for (int32_t c = 0; c < cables.numPatchCables; c++) {
		keys.push_back(PatchCableSet::getParamId(cables.patchCables[c].destination, cables.patchCables[c].from));
	}
	return keys;
}

std::optional<int32_t> baseline_at(const std::vector<Base>& bases, int32_t key) {
	for (const auto& [k, offset, baseline] : bases) {
		if (k == key) {
			return baseline;
		}
	}
	return std::nullopt;
}

constexpr int32_t kParamBaseline = 1 << 20;
constexpr int32_t kCcBaseline = 5 << 24;
constexpr int32_t kRouteBaseline = 1 << 22;
constexpr uint8_t kCc = 74;

/// Make @p value @p owner's baseline of param @p id, as the spec's seed.
void seed_baseline(Song& song, const deluge::project::OwnerId& owner, deluge::plugin::ParamId id, int32_t value) {
	const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh};
	deluge::model::set_baseline(song, owner, id, value);
}

/// Make @p value @p owner's baseline of CC @p cc, as the spec's seed.
void seed_cc_baseline(Song& song, const deluge::project::OwnerId& owner, uint8_t cc, int32_t value) {
	const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh};
	deluge::model::set_cc_baseline(song, owner, cc, value);
}

/// Make @p amount @p owner's route of cable @p cable, as the spec's seed, and follow it.
void seed_route(Song& song, const deluge::project::OwnerId& owner,
                const deluge::instruments::classic::patch::CableRecord& cable, int32_t amount) {
	{
		const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh};
		(*song.project.baselines.by_owner.write(owner,
		                                        deluge::edits::sink<deluge::project::BaselineRecords>(song.project)))
		    .routes[deluge::bridge::cable_depth(cable.source, cable.target)] =
		    deluge::project::RouteBaseline{.amount = amount, .polarity = 1};
	}
	deluge::model::follow_baselines(song, owner);
}

} // namespace

// clang-format off
describe lane_walks("a collection's stored-lane and base walks", ${
	it("visits a synth's patched params as reading them key by key does, each with its owner's baseline", _ {
		spec::SongFixture f = spec::make_synth_song();
		PatchedParamSet& set = *f.clip->paramManager.getPatchedParamSet();
		seed_baseline(*f.song, set.baselineOwner(), deluge::bridge::paramIdOf(set.getParamKind(), 1), kParamBaseline);
		const std::vector<Base> bases = walked_bases(set);
		expect(bases).to_equal(per_key_bases(set, param_keys(set)));
		expect(baseline_at(bases, 1)).to_equal(std::optional<int32_t>{kParamBaseline});
		expect(set.baselineReader().of(1)).to_equal(kParamBaseline);
	});

	it("visits a MIDI clip's CCs with the owner's CC baselines", _ {
		spec::SongFixture f = spec::make_midi_song();
		MIDIParamCollection& ccs = *f.clip->paramManager.getMIDIParamCollection();
		seed_cc_baseline(*f.song, ccs.baselineOwner(), kCc, kCcBaseline);
		std::vector<int32_t> keys;
		for (int32_t cc = 0; cc < 128; cc++) {
			keys.push_back(cc);
		}
		const std::vector<Base> bases = walked_bases(ccs);
		expect(bases).to_equal(per_key_bases(ccs, keys));
		expect(baseline_at(bases, kCc)).to_equal(std::optional<int32_t>{kCcBaseline});
	});

	it("visits a cable set's cables with their routes' amounts", _ {
		spec::SongFixture f = spec::make_synth_song();
		const deluge::project::OwnerId owner = deluge::project::OwnerId::instrument(f.clip->output->id().value_or(0));
		const deluge::instruments::classic::patch::CableRecord added{
		    PatchSource::Random,
		    deluge::instruments::classic::patch::CableTarget::param(
		        static_cast<uint8_t>(deluge::modulation::params::LOCAL_PAN)),
		    deluge::instruments::classic::patch::CablePolarity::Bipolar};
		deluge::edits::EditCable add = deluge::edits::EditCable::add({.owner = owner, .clip_id = f.clip->id()}, added);
		deluge::edits::Context ctx{*f.song, f.song->project};
		expect(deluge::edits::apply(ctx, add)).to_equal(Error::NONE);
		PatchCableSet& cables = *f.clip->paramManager.getPatchCableSet();
		const int32_t key = PatchCableSet::getParamId(added.target, added.source);
		seed_route(*f.song, cables.baselineOwner(), added, kRouteBaseline);
		const std::vector<Base> bases = walked_bases(cables);
		expect(bases).to_equal(per_key_bases(cables, cable_keys(cables)));
		expect(baseline_at(bases, key)).to_equal(std::optional<int32_t>{kRouteBaseline});
	});

	it("gives a set with no model baseline 0 and its own store's lanes", _ {
		ParamCollectionSummary summary{};
		PatchedParamSet set{&summary};
		(void)set.docForParam(0);
		const std::vector<Base> bases = walked_bases(set);
		expect(bases).to_equal(per_key_bases(set, param_keys(set)));
		expect(bases.size()).to_be_greater_than(0u);
		for (const auto& [key, offset, baseline] : bases) {
			expect(baseline).to_equal(0);
		}
		expect(set.baselineReader().of(0)).to_equal(0);
	});
});
// clang-format on

CPPSPEC_SPEC(lane_walks)
