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

/// @file
/// @brief The one structure-follow step (P5-4a2c3b3): a structural model edit marks its owner in its own song, and the
/// publish has the marked set rebuild from the model's list.

#include "definitions_cxx.hpp"
#include "model/clip/instrument_clip.h"
#include "model/edits/cable_model.h"
#include "model/song/song.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/param.h"
#include "modulation/params/structure_follow.h"
#include "modulation/patch/patch_cable_set.h"
#include "project/owner_key.h"
#include "project/param_address.h"
#include "support/cable_invariant.h"
#include "support/song_fixture.h"

#include <cstdint>

#include "cppspec.hpp"

import deluge.instruments.classic.patch;

using namespace deluge::ui::scenes;
using deluge::project::OwnerId;
using deluge::project::ParamAddress;
namespace params = deluge::modulation::params;

namespace {

ParamAddress owner_of(const spec::SongFixture& f) {
	return {.owner = OwnerId::instrument(*f.instrument->id()), .clip_id = f.clip->id()};
}

const deluge::instruments::classic::patch::CableRecord kCutoff{
    PatchSource::Random, deluge::instruments::classic::patch::CableTarget::param(params::LOCAL_LPF_FREQ),
    deluge::instruments::classic::patch::CablePolarity::Bipolar};

} // namespace

describe structure_follow(
    "the structure-follow step", $ {
	    it(
	        "keeps a mark in the song that made it until that song publishes", _ {
		        spec::SongFixture f = spec::make_synth_song();
		        expect(f.song->pendingStructure.empty()).to_equal(true);
		        expect(deluge::edits::cables::add(*f.song, owner_of(f), kCutoff).has_value()).to_equal(true);
		        expect(f.song->pendingStructure.empty()).to_equal(false);
		        deluge::modulation::publishDirtyLanes(true);
		        expect(f.song->pendingStructure.empty()).to_equal(true);
	        });

	    it(
	        "has a marked cable set follow its list at the publish", _ {
		        spec::SongFixture f = spec::make_synth_song();
		        PatchCableSet& set = *f.clip->paramManager.getPatchCableSet();
		        expect(deluge::edits::cables::add(*f.song, owner_of(f), kCutoff).has_value()).to_equal(true);
		        expect(set.listChanged()).to_equal(true);
		        deluge::modulation::publishDirtyLanes(true);
		        expect(set.listChanged()).to_equal(false);
		        expect(set.getPatchCableIndex(kCutoff.source, kCutoff.target)).not_().to_equal(uint8_t{255});
		        expect(deluge::test::cables_follow_list(set)).to_equal(true);
	        });

	    it(
	        "follows a mark at once when asked, as an undo does", _ {
		        spec::SongFixture f = spec::make_synth_song();
		        PatchCableSet& set = *f.clip->paramManager.getPatchCableSet();
		        expect(deluge::edits::cables::add(*f.song, owner_of(f), kCutoff).has_value()).to_equal(true);
		        const deluge::project::OwnerKey key{.owner = owner_of(f).owner, .clip_id = owner_of(f).clip_id};
		        deluge::modulation::followStructureNow(*f.song, key, deluge::modulation::StructureKind::Cables);
		        expect(set.listChanged()).to_equal(false);
		        expect(deluge::test::cables_follow_list(set)).to_equal(true);
	        });

	    it(
	        "refuses a cable mark that names no param, rather than recompute some other param's patching", _ {
		        spec::SongFixture f = spec::make_synth_song();
		        PatchCableSet& set = *f.clip->paramManager.getPatchCableSet();
		        const deluge::project::OwnerKey key{.owner = owner_of(f).owner, .clip_id = owner_of(f).clip_id};
		        deluge::modulation::markStructureChanged(*f.song, key, deluge::modulation::StructureKind::Cables);
		        expect(set.listChanged()).to_equal(false);
		        expect(f.song->pendingStructure.empty()).to_equal(true);
	        });
    });

CPPSPEC_SPEC(structure_follow)
