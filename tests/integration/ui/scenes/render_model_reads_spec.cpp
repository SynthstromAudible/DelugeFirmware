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
// The render reads lanes and param stores only through what is published to it: what it does that would reach them in
// the model reads published data instead, and a read that reaches the model anyway is a counted fault that finds
// nothing and changes nothing.

#include "definitions_cxx.hpp"
#include "memory/heaps.h"
#include "model/baselines.h"
#include "model/note/row_publication.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/param_tree.h"
#include "model/song/song.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/param.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable_set.h"
#include "playback/move_section.h"
#include "project/lane_write_scope.h"
#include "project/param_address.h"
#include "util/structural_edit_probe.h"

#include <cstdint>
#include <string_view>

#include "support/song_fixture.h"

#include "cppspec.hpp"

import deluge.instruments.classic.patch;

namespace spec = deluge::ui::scenes::spec;

namespace {

/// How many spans the site @p site has recorded so far, over each source line it was opened at.
uint32_t span_count(const char* site) {
	static std::string_view wanted;
	static uint32_t found;
	wanted = site;
	found = 0;
	deluge::playback::MaskedSpan::forEachSite([](const deluge::playback::MaskedSpan::Site& each) {
		if (std::string_view{each.name} == wanted) {
			found += each.count;
		}
	});
	return found;
}

} // namespace

// clang-format off
describe render_model_reads("the render's reads of a song's lanes", ${
	it("switches the song's automation mode on the render without reading the model", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		f.song->setParamsInAutomationMode(true);
		const uint32_t reads = deluge::modulation::renderModelReads;
		{
			// A song swap into an arranger song at a launch event runs setupPlayback on the render
			const deluge::memory::RenderBlock block;
			f.song->setParamsInAutomationMode(false);
		}
		expect(deluge::modulation::renderModelReads - reads).to_equal(0u);
		spec::make_current(nullptr);
	});

	it("reads the unheld lane for a bound set's lane on the render, leaving the set bound", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		ParamSet* const set = f.clip->paramManager.getPatchedParamSet();
		expect(set).not_().to_be_null();
		if (set != nullptr) {
			const deluge::project::DocAutoParam* const bound = set->docForParam(0);
			const uint32_t reads = deluge::modulation::renderModelReads;
			const deluge::project::DocAutoParam* seen = nullptr;
			{
				const deluge::memory::RenderBlock block;
				seen = set->docForParam(0);
			}
			expect(deluge::modulation::renderModelReads - reads).to_equal(1u);
			deluge::modulation::renderModelReads = reads; // this leg's own fault
			expect(seen).not_().to_equal(bound);
			expect(set->docForParam(0)).to_equal(bound);
		}
		spec::make_current(nullptr);
	});

	it("reads the unheld lane for a cable's lane on the render, making none", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		ParamSet* const set = f.clip->paramManager.getPatchedParamSet();
		PatchCableSet* const cables = f.clip->paramManager.getPatchCableSet();
		expect(cables).not_().to_be_null();
		if (set != nullptr && cables != nullptr && cables->numPatchCables > 0) {
			const uint32_t reads = deluge::modulation::renderModelReads;
			const deluge::project::DocAutoParam* unheld = nullptr;
			const deluge::project::DocAutoParam* seen = nullptr;
			{
				const deluge::memory::RenderBlock block;
				unheld = set->docForParam(0);
				seen = cables->docForParam(0);
			}
			deluge::modulation::renderModelReads = reads; // this leg's own faults
			expect(seen).to_equal(unheld);
		}
		spec::make_current(nullptr);
	});

	it("makes and binds a cable's lanes with the render live, and plays them from what is published", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		PatchCableSet* const cables = f.clip->paramManager.getPatchCableSet();
		expect(cables).not_().to_be_null();
		if (cables != nullptr) {
			const uint32_t held = deluge::heldStructuralEdits(deluge::StructuralContainer::PARAM_STORE);
			const uint32_t noted = deluge::notedStructuralEdits(deluge::StructuralContainer::PARAM_STORE);
			const deluge::instruments::classic::patch::CableTarget resonance = deluge::instruments::classic::patch::CableTarget::param(deluge::modulation::params::LOCAL_LPF_RESONANCE);
			// The cable made: its lane starts as the set's own, derived lane, then moves into the model's table
			expect(cables->appendCable({.source = PatchSource::Random, .target = resonance})).not_().to_be_null();
			const uint8_t index = cables->getPatchCableIndex(PatchSource::Random, resonance);
			expect(index).not_().to_equal(255);
			if (index != 255) {
				{
					const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
					(void)cables->docForParam(index)->write_nodes().insertSorted(0);
				}
				// Bound into the tree: the depths relocate into the model's slot
				if (const std::optional<deluge::bridge::ParamOwnerKey> key =
				        deluge::bridge::tree_key_for(f.clip->output, f.clip)) {
					deluge::bridge::bind_to_tree(f.song->project, *key, f.clip->paramManager);
				}
				expect(deluge::heldStructuralEdits(deluge::StructuralContainer::PARAM_STORE)).to_equal(held);
				expect(deluge::notedStructuralEdits(deluge::StructuralContainer::PARAM_STORE)).to_be_greater_than(noted);
				deluge::modulation::markLanesChanged(*cables);
				deluge::modulation::publishDirtyLanes(true);
				f.song->live.rows.settle(*f.song); // the render takes the job's batch
				const int32_t paramId = PatchCableSet::getParamId(resonance, PatchSource::Random);
				const uint32_t reads = deluge::modulation::renderModelReads;
				std::size_t played = 0;
				{
					const deluge::memory::RenderBlock block;
					played = cables->playedLane(paramId).size();
				}
				expect(played).to_equal(std::size_t{1});
				expect(deluge::modulation::renderModelReads - reads).to_equal(0u);
			}
		}
		spec::make_current(nullptr);
	});

	it("holds the render off through a baseline edit", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const uint32_t records = span_count("edit:records");
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			deluge::model::set_baseline(*f.song, deluge::project::OwnerId::instrument(*f.instrument->id()),
			                            deluge::bridge::paramIdOf(deluge::modulation::params::Kind::Patched, 0), 0x10000000);
		}
		expect(span_count("edit:records")).to_be_greater_than(records);
		spec::make_current(nullptr);
	});
});
// clang-format on

CPPSPEC_SPEC(render_model_reads)
