// A kit clip's rows as records: which rows it has and their order, read and put back through the song's row access.

#include "model/clip/instrument_clip.h"
#include "model/drum/gate_drum.h"
#include "model/note/note_row.h"
#include "model/song/song.h"
#include "project/capture_stores.h"
#include "project/lane_write_scope.h"
#include "project/shared.h"
#include "project/topology/ids.h"

#include "support/song_fixture.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.project.row_order;

using namespace deluge::ui::scenes;
using deluge::project::NoteRowId;

namespace {

/// @return The ids of @p clip's rows, in order.
std::vector<NoteRowId> row_ids(const InstrumentClip& clip) {
	std::vector<NoteRowId> ids;
	for (const NoteRow& row : clip.noteRows) {
		ids.push_back(row.row_id().value_or(NoteRowId{0}));
	}
	return ids;
}

/// @return @p f's clip's row order as the song's records read it; empty for none.
std::vector<NoteRowId> recorded_order(spec::SongFixture& f) {
	const deluge::project::Shared<deluge::project::RowOrder> order =
	    f.song->project.row_order_version(deluge::project::ClipId{f.clip->id()});
	return order ? order->rows : std::vector<NoteRowId>{};
}

/// @return A kit song whose clip has three gate drum rows.
spec::SongFixture kit_of_three() {
	spec::SongFixture f = spec::make_kit_song();
	for (int32_t i = 0; i < 3; i++) {
		(void)spec::add_drum<GateDrum>(f);
	}
	return f;
}

} // namespace

// clang-format off
describe kit_row_records("a kit clip's rows as records", ${
	it("reads a kit clip's order from its rows", _ {
		spec::SongFixture f = kit_of_three();
		expect(std::ssize(f.clip->noteRows)).to_equal(std::ptrdiff_t{3});
		expect(recorded_order(f)).to_equal(row_ids(*f.clip));
	});

	it("has no order for a melodic clip", _ {
		spec::SongFixture f = spec::make_synth_song();
		expect(static_cast<bool>(f.song->project.row_order_version(deluge::project::ClipId{f.clip->id()})))
		    .to_be_false();
	});

	it("puts a kit clip's rows in a recorded order", _ {
		spec::SongFixture f = kit_of_three();
		const std::vector<NoteRowId> ids = row_ids(*f.clip);
		{
			const deluge::project::LaneWriteScope undo{deluge::project::LaneWrite::Undo};
			deluge::project::RowOrderRecords::restore(
			    f.song->project, f.clip->id(),
			    deluge::project::Shared<deluge::project::RowOrder>::make(deluge::project::RowOrder{{ids[2], ids[0]}}),
			    {});
		}
		expect(row_ids(*f.clip)).to_equal(std::vector<NoteRowId>{ids[2], ids[0], ids[1]});
	});
});
// clang-format on

DELUGE_SPEC(kit_row_records_spec, kit_row_records)
