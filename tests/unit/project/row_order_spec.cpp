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

#include "project/capture_stores.h"
#include "project/captured_versions.h"
#include "project/lane_write_scope.h"
#include "project/row_access.h"
#include "project/shared.h"
#include "project/song.h"
#include "project/topology/ids.h"

#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include <cppspec.hpp>

import deluge.project.row_order;
import deluge.project.transaction;

using deluge::project::ClipId;
using deluge::project::LaneWrite;
using deluge::project::LaneWriteScope;
using deluge::project::merged_into;
using deluge::project::named_in;
using deluge::project::NoteRowId;
using deluge::project::RowOrder;
using deluge::project::RowOrderRecords;
using deluge::project::Shared;

namespace {

constexpr uint32_t kKitClip = 7;

// cppspec spells its spec context `context`: the row access's field of that name is reached with it set aside
#pragma push_macro("context")
#undef context

/// A row access standing in for the app's: clip kKitClip is a kit clip whose rows are `rows`; any other is ordered by
/// pitch.
struct FakeRows {
	RowOrder rows{{NoteRowId{1}, NoteRowId{2}, NoteRowId{3}}};
	std::optional<RowOrder> reordered;

	static std::optional<RowOrder> order(const deluge::project::Song& /*song*/, ClipId clip, void* context) {
		if (std::to_underlying(clip) != kKitClip) {
			return std::nullopt;
		}
		return static_cast<FakeRows*>(context)->rows;
	}
	static void reorder(deluge::project::Song& /*song*/, ClipId /*clip*/, const RowOrder& order, void* context) {
		auto* fake = static_cast<FakeRows*>(context);
		fake->reordered = order;
		fake->rows = order;
	}
	void install(deluge::project::Song& song) {
		song.set_row_access({.order = &order, .reorder = &reorder, .context = this});
	}
};

#pragma pop_macro("context")

} // namespace

// clang-format off
describe row_order("a kit clip's row order as a captured record", ${
	it("reads a kit clip's order through the row access", _ {
		deluge::project::Song song;
		FakeRows fake;
		fake.install(song);
		const Shared<RowOrder> version = song.row_order_version(ClipId{kKitClip});
		expect(version ? version->rows : std::vector<NoteRowId>{}).to_equal(fake.rows.rows);
	});

	it("has no version for a clip ordered by pitch", _ {
		deluge::project::Song song;
		FakeRows fake;
		fake.install(song);
		expect(static_cast<bool>(RowOrderRecords::live(song, 8))).to_be_false();
	});

	it("notes a clip's order once per transaction, before it changes", _ {
		deluge::project::Song song;
		FakeRows fake;
		fake.install(song);
		deluge::project::Transaction transaction{song};
		{
			const LaneWriteScope edit{LaneWrite::Edit};
			song.note_row_order(ClipId{kKitClip}, transaction);
			fake.rows = RowOrder{{NoteRowId{2}, NoteRowId{1}, NoteRowId{3}}};
			song.note_row_order(ClipId{kKitClip}, transaction);
		}
		const deluge::project::CapturedVersions got = transaction.take();
		const auto& pairs = got.of<RowOrderRecords>();
		expect(pairs.size()).to_equal(1UZ);
		expect(std::pair{pairs[0].before->rows, pairs[0].after->rows})
		    .to_equal(std::pair{std::vector<NoteRowId>{NoteRowId{1}, NoteRowId{2}, NoteRowId{3}},
		                        std::vector<NoteRowId>{NoteRowId{2}, NoteRowId{1}, NoteRowId{3}}});
	});

	it("holds no pair for an order a transaction left as it was", _ {
		deluge::project::Song song;
		FakeRows fake;
		fake.install(song);
		deluge::project::Transaction transaction{song};
		{
			const LaneWriteScope edit{LaneWrite::Edit};
			song.note_row_order(ClipId{kKitClip}, transaction);
		}
		expect(transaction.take().of<RowOrderRecords>().size()).to_equal(0UZ);
	});

	it("puts an order back through the row access", _ {
		deluge::project::Song song;
		FakeRows fake;
		fake.install(song);
		{
			const LaneWriteScope undo{LaneWrite::Undo};
			RowOrderRecords::restore(song, kKitClip, Shared<RowOrder>::make(RowOrder{{NoteRowId{3}, NoteRowId{1}}}), {});
		}
		expect(fake.reordered).to_equal(std::optional{RowOrder{{NoteRowId{3}, NoteRowId{1}}}});
	});

	it("changes nothing for a restore to no order", _ {
		deluge::project::Song song;
		FakeRows fake;
		fake.install(song);
		{
			const LaneWriteScope undo{LaneWrite::Undo};
			RowOrderRecords::restore(song, kKitClip, Shared<RowOrder>{}, {});
		}
		expect(fake.reordered.has_value()).to_be_false();
	});

	it("judges an order by the rows a step named alone", _ {
		const RowOrder live{{NoteRowId{1}, NoteRowId{9}, NoteRowId{2}, NoteRowId{3}}};
		const RowOrder named{{NoteRowId{3}, NoteRowId{2}, NoteRowId{1}}};
		expect(named_in(live, named)).to_equal(RowOrder{{NoteRowId{1}, NoteRowId{2}, NoteRowId{3}}});
	});

	it("puts an order back keeping a row it does not name before the row it precedes", _ {
		const RowOrder back{{NoteRowId{3}, NoteRowId{1}, NoteRowId{2}}};
		const RowOrder live{{NoteRowId{1}, NoteRowId{9}, NoteRowId{2}, NoteRowId{3}}};
		expect(merged_into(back, live, RowOrder{{NoteRowId{1}, NoteRowId{2}, NoteRowId{3}}}))
		    .to_equal(RowOrder{{NoteRowId{3}, NoteRowId{1}, NoteRowId{9}, NoteRowId{2}}});
	});

	it("puts last the rows it does not name that precede none, in their order", _ {
		const RowOrder back{{NoteRowId{2}, NoteRowId{1}}};
		const RowOrder live{{NoteRowId{1}, NoteRowId{2}, NoteRowId{8}, NoteRowId{9}}};
		expect(merged_into(back, live, RowOrder{{NoteRowId{1}, NoteRowId{2}}}))
		    .to_equal(RowOrder{{NoteRowId{2}, NoteRowId{1}, NoteRowId{8}, NoteRowId{9}}});
	});

	it("puts an order back as it is where it names every row", _ {
		const RowOrder back{{NoteRowId{2}, NoteRowId{1}, NoteRowId{3}}};
		const RowOrder live{{NoteRowId{1}, NoteRowId{2}}};
		expect(merged_into(back, live, live)).to_equal(back);
	});

	it("drops from the order put back a row its step made", _ {
		const RowOrder back{{NoteRowId{1}, NoteRowId{2}}};
		const RowOrder live{{NoteRowId{4}, NoteRowId{1}, NoteRowId{9}, NoteRowId{2}}};
		const RowOrder left{{NoteRowId{4}, NoteRowId{1}, NoteRowId{2}}};
		expect(merged_into(back, live, left)).to_equal(RowOrder{{NoteRowId{1}, NoteRowId{9}, NoteRowId{2}}});
	});
});
// clang-format on

CPPSPEC_SPEC(row_order)
