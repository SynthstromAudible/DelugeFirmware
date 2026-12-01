// A kit's drums are pooled by id and read in its rows' order: the pool finds a drum by its id, and the accessors walk
// the rows record, which a reorder of the rows reorders.

#include "model/drum/gate_drum.h"
#include "model/edits/edit.h"
#include "model/edits/kit_row_edits.h"
#include "model/instrument/kit.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/song/song.h"

#include "support/song_fixture.h"

#include "cppspec.hpp"

#include "support/spec_main.h"

#include <vector>

using namespace deluge::ui::scenes;

namespace {

/// The drums @p kit's accessors walk, in order.
std::vector<Drum*> walked(Kit& kit) {
	std::vector<Drum*> drums;
	kit.for_each_drum([&](Drum& drum) { drums.push_back(&drum); });
	return drums;
}

deluge::project::KitRowId row_of(const Drum* drum) {
	return deluge::project::KitRowId{drum->id().value_or(0)};
}

} // namespace

// clang-format off
describe kit_drums("a kit's drums: a pool by id, read in its rows' order", ${
	it("finds each drum by its id, and walks them in row order", _ {
		spec::SongFixture f = spec::make_kit_song();
		auto* kit = static_cast<Kit*>(f.instrument);
		GateDrum* a = spec::add_drum<GateDrum>(f);
		GateDrum* b = spec::add_drum<GateDrum>(f);
		GateDrum* c = spec::add_drum<GateDrum>(f);
		expect(kit->pool().size()).to_equal(std::size_t{3});
		expect(kit->drum(row_of(b)) == b).to_equal(true);
		expect(kit->drum(deluge::project::KitRowId{0xFFFFFF}) == nullptr).to_equal(true);
		expect(walked(*kit) == std::vector<Drum*>{a, b, c}).to_equal(true);
		expect(kit->drum_at(1) == b).to_equal(true);
		expect(kit->drum_at(3) == nullptr).to_equal(true);
		expect(kit->index_of(c) == std::optional<int32_t>{2}).to_equal(true);
	});

	it("follows the rows when they are reordered, and drops a drum whose row goes", _ {
		spec::SongFixture f = spec::make_kit_song();
		auto* kit = static_cast<Kit*>(f.instrument);
		GateDrum* a = spec::add_drum<GateDrum>(f);
		GateDrum* b = spec::add_drum<GateDrum>(f);
		GateDrum* c = spec::add_drum<GateDrum>(f);
		deluge::edits::Context ctx{*f.song, f.song->project};
		deluge::edits::writes::move_kit_row(ctx, *kit, row_of(c), 0);
		expect(walked(*kit) == std::vector<Drum*>{c, a, b}).to_equal(true);
		expect(kit->index_of(a) == std::optional<int32_t>{1}).to_equal(true);
		kit->removeDrum(b);
		expect(kit->drum(row_of(b)) == nullptr).to_equal(true);
		expect(walked(*kit) == std::vector<Drum*>{c, a}).to_equal(true);
	});

	it("walks every drum even when each step's write replaces the records", _ {
		spec::SongFixture f = spec::make_kit_song();
		auto* kit = static_cast<Kit*>(f.instrument);
		GateDrum* a = spec::add_drum<GateDrum>(f);
		GateDrum* b = spec::add_drum<GateDrum>(f);
		GateDrum* c = spec::add_drum<GateDrum>(f);
		std::vector<Drum*> seen;
		for (Drum* drum : kit->drums()) {
			seen.push_back(drum);
			deluge::bridge::refresh_topology(*f.song); // a write's end: the track records are replaced
		}
		expect(seen == std::vector<Drum*>{a, b, c}).to_equal(true);
	});
});

DELUGE_SPEC(kit_drums_spec, kit_drums)
