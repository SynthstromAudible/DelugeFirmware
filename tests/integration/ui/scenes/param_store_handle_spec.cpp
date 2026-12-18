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
// deluge::bridge::ParamStoreHandle: a handle finds its owner's tree slot by key, and on the interaction tier keeps the
// slot it found while the map it searched holds the same entries.

#include "memory/heaps.h"
#include "model/project_bridge/param_store_handle.h"
#include "model/project_bridge/param_tree.h"
#include "modulation/params/lane_publication.h"
#include "project/backed_params.h"
#include "project/param_address.h"
#include "project/song.h"

#include <cstdint>
#include <type_traits>
#include <utility>

#include "cppspec.hpp"

namespace {

deluge::bridge::ParamOwnerKey instrument_key(uint32_t owner) {
	return deluge::project::BackedParamKey{.owner = deluge::project::OwnerId::instrument(owner)};
}

} // namespace

// clang-format off
describe param_store_handle("ParamStoreHandle", ${
	it("finds a slot made after its last lookup", _ {
		deluge::project::Song model;
		const deluge::bridge::ParamStoreHandle handle{.model = &model, .owner = instrument_key(1)};
		expect(handle.manager()).to_be_null();
		deluge::project::DocParamManager* const made = &deluge::bridge::tree_slot(model, instrument_key(1));
		expect(handle.manager()).to_equal(made);
	});

	it("is a counted fault on the render, which finds no slot", _ {
		deluge::project::Song model;
		const deluge::bridge::ParamStoreHandle handle{.model = &model, .owner = instrument_key(1)};
		deluge::project::DocParamManager* const made = &deluge::bridge::tree_slot(model, instrument_key(1));
		const uint32_t reads = deluge::modulation::renderModelReads;
		{
			const deluge::memory::RenderBlock block;
			expect(handle.manager()).to_be_null();
		}
		expect(deluge::modulation::renderModelReads - reads).to_equal(1u);
		deluge::modulation::renderModelReads = reads; // this leg's own fault
		expect(handle.manager()).to_equal(made);
	});

	it("names one song and owner for its life", _ {
		// The slot it keeps is found for them: an owner changed in place would read another's
		expect(std::is_assignable_v<decltype((std::declval<deluge::bridge::ParamStoreHandle&>().owner)),
		                            deluge::bridge::ParamOwnerKey>).to_equal(false);
		expect(std::is_assignable_v<decltype((std::declval<deluge::bridge::ParamStoreHandle&>().model)),
		                            deluge::project::Song*>).to_equal(false);
	});
});
// clang-format on

CPPSPEC_SPEC(param_store_handle)
