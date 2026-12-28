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

#include "libdeluge/system.h"
#include "model/note/note_vector.h"
#include "playback/move_section.h"
#include "project/edit_guard.h"
#include "project/param_node.h"
#include "util/structural_edit_probe.h"

#include <cstdint>
#include <string_view>
#include <tuple>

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
	it("leaves the render live through a lane or param-store edit", _ {
		for (const ModelEdit kind : {ModelEdit::NodeKernel, ModelEdit::NodesAtIndex, ModelEdit::LaneNodes, ModelEdit::ParamStore}) {
			const int32_t depth = deluge_audio_excluded_depth();
			const uint32_t spans = span_count("edit:nodes") + span_count("edit:topology");
			{
				const EditGuard guard{kind};
				expect(deluge_audio_excluded_depth()).to_equal(depth);
			}
			expect(span_count("edit:nodes") + span_count("edit:topology")).to_equal(spans);
		}
	});

	it("holds the render off through a note, topology or record edit, timed under its site", _ {
		const uint32_t nodes = span_count("edit:nodes");
		const uint32_t topology = span_count("edit:topology");
		const int32_t depth = deluge_audio_excluded_depth();
		{
			const EditGuard guard{ModelEdit::Nodes};
			expect(deluge_audio_excluded_depth()).to_equal(depth + 1);
		}
		{
			const EditGuard guard{ModelEdit::Topology};
			expect(deluge_audio_excluded_depth()).to_equal(depth + 1);
		}
		const uint32_t records = span_count("edit:records");
		{
			const EditGuard guard{ModelEdit::Records};
			expect(deluge_audio_excluded_depth()).to_equal(depth + 1);
		}
		expect(span_count("edit:nodes")).to_equal(nodes + 1);
		expect(span_count("edit:topology")).to_equal(topology + 1);
		expect(span_count("edit:records")).to_equal(records + 1);
	});

	it("names a nest by its outermost guard", _ {
		const uint32_t nodes = span_count("edit:nodes");
		{
			const EditGuard outer{ModelEdit::Nodes};
			const EditGuard inner{ModelEdit::LaneNodes};
		}
		expect(span_count("edit:nodes")).to_equal(nodes + 1);
	});

	it("edits a row's notes with the render running, and counts it as no unguarded edit", _ {
		const uint32_t held = deluge::heldStructuralEdits(StructuralContainer::ROW_RECORD);
		const uint32_t unguarded = deluge::unguardedStructuralEdits(StructuralContainer::ROW_RECORD);
		NoteVector notes;
		(void)notes.insert_sorted(5);
		expect(std::tuple{deluge::heldStructuralEdits(StructuralContainer::ROW_RECORD),
		                  deluge::unguardedStructuralEdits(StructuralContainer::ROW_RECORD)})
		    .to_equal(std::tuple{held, unguarded});
	});

	it("never counts an unheld lane or param-store edit as unguarded", _ {
		const uint32_t lanes = deluge::unguardedStructuralEdits(StructuralContainer::LANE_NODES);
		const uint32_t stores = deluge::unguardedStructuralEdits(StructuralContainer::PARAM_STORE);
		const uint32_t kernels = deluge::unguardedStructuralEdits(StructuralContainer::NODE_KERNEL);
		deluge::project::ParamNodeVector nodes;
		(void)nodes.insertSorted(5);
		deluge::noteStructuralEdit(StructuralContainer::PARAM_STORE);
		deluge::noteStructuralEdit(StructuralContainer::NODE_KERNEL);
		expect(deluge::unguardedStructuralEdits(StructuralContainer::LANE_NODES)).to_equal(lanes);
		expect(deluge::unguardedStructuralEdits(StructuralContainer::PARAM_STORE)).to_equal(stores);
		expect(deluge::unguardedStructuralEdits(StructuralContainer::NODE_KERNEL)).to_equal(kernels);
	});

	it("reports a note insert and a lane node insert as different containers", _ {
		const uint32_t rows = noted(StructuralContainer::ROW_RECORD);
		const uint32_t laneNodes = noted(StructuralContainer::LANE_NODES);
		NoteVector notes;
		(void)notes.insert_sorted(5);
		expect(noted(StructuralContainer::ROW_RECORD)).to_equal(rows + 1);
		expect(noted(StructuralContainer::LANE_NODES)).to_equal(laneNodes);
		deluge::project::ParamNodeVector nodes;
		(void)nodes.insertSorted(5);
		expect(noted(StructuralContainer::ROW_RECORD)).to_equal(rows + 1);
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
