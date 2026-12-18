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
// The app's edit hooks: which container an edit reports to the probe, the compound check's depth, and the span each
// outermost guard that holds the render off is timed under.

#include "model/note/note_vector.h"
#include "playback/move_section.h"
#include "project/edit_guard.h"
#include "project/param_node.h"
#include "util/structural_edit_probe.h"

#include <cstdint>
#include <string_view>

#include "cppspec.hpp"

namespace {

/// How many spans @p site has recorded so far.
uint32_t span_count(const char* site) {
	static std::string_view wanted;
	static uint32_t found;
	wanted = site;
	found = 0;
	deluge::playback::MaskedSpan::forEachSite([](const deluge::playback::MaskedSpan::Site& each) {
		if (std::string_view{each.name} == wanted) {
			found = each.count;
		}
	});
	return found;
}

uint32_t noted(deluge::StructuralContainer kind) {
	return deluge::notedStructuralEdits(kind);
}

} // namespace

using deluge::StructuralContainer;
using deluge::project::EditGuard;
using deluge::project::ModelEdit;

// clang-format off
describe model_edit_span("the app's model edit hooks", ${
	it("times a held lane kernel under edit:lanes", _ {
		const uint32_t before = span_count("edit:lanes");
		{
			const EditGuard guard{ModelEdit::NodeKernel};
		}
		expect(span_count("edit:lanes")).to_equal(before + 1);
	});

	it("names a nest by its outermost guard", _ {
		const uint32_t stores = span_count("edit:param-store");
		const uint32_t lanes = span_count("edit:lanes");
		{
			const EditGuard outer{ModelEdit::ParamStore};
			const EditGuard inner{ModelEdit::LaneNodes};
		}
		expect(span_count("edit:param-store")).to_equal(stores + 1);
		expect(span_count("edit:lanes")).to_equal(lanes);
	});

	it("reports a note insert and a lane node insert as different containers", _ {
		const uint32_t vectors = noted(StructuralContainer::ORDERED_POS_VECTOR);
		const uint32_t laneNodes = noted(StructuralContainer::LANE_NODES);
		NoteVector notes;
		(void)notes.insertSorted(5);
		expect(noted(StructuralContainer::ORDERED_POS_VECTOR)).to_equal(vectors + 1);
		expect(noted(StructuralContainer::LANE_NODES)).to_equal(laneNodes);
		deluge::project::ParamNodeVector nodes;
		(void)nodes.insertSorted(5);
		expect(noted(StructuralContainer::ORDERED_POS_VECTOR)).to_equal(vectors + 1);
		expect(noted(StructuralContainer::LANE_NODES)).to_equal(laneNodes + 1);
	});

	it("counts an indexed node op alone as lone and one inside a kernel as not", _ {
		deluge::project::ParamNodeVector nodes;
		const uint32_t lone = deluge::loneIndexedNodeEdits();
		(void)nodes.insertAt(0);
		expect(deluge::loneIndexedNodeEdits()).to_equal(lone + 1);
		{
			const EditGuard kernel{ModelEdit::NodeKernel};
			(void)nodes.insertAt(0);
		}
		expect(deluge::loneIndexedNodeEdits()).to_equal(lone + 1);
	});
});
// clang-format on

CPPSPEC_SPEC(model_edit_span)
