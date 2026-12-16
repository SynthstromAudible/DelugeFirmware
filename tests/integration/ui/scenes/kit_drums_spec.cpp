// A kit's drums are pooled by id and read in its rows' order: the pool finds a drum by its id, and the accessors walk
// the rows record, which a reorder of the rows reorders.

#include "definitions_cxx.hpp"
#include "io/midi/mapping_index_stale.h"
#include "memory/heaps.h"
#include "model/drum/gate_drum.h"
#include "model/edits/edit.h"
#include "model/edits/kit_row_edits.h"
#include "model/instrument/kit.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/song/song.h"
#include "model/topology/track_table.h"
#include "project/doc_drum.h"
#include "project/lane_write_scope.h"
#include "project/topology/ids.h"
#include "storage/storage_manager.h"

#include "support/song_fixture.h"

#include "support/printers/kit_rows_printer.h"
#include "support/printers/optional_printer.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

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
		expect(kit->drum(row_of(b))).to_equal(static_cast<Drum*>(b));
		expect(kit->drum(deluge::project::KitRowId{0xFFFFFF})).to_be_null();
		expect(walked(*kit)).to_equal(std::vector<Drum*>{a, b, c});
		expect(kit->drum_at(1)).to_equal(static_cast<Drum*>(b));
		expect(kit->drum_at(3)).to_be_null();
		expect(kit->index_of(c)).to_equal(std::optional<int32_t>{2});
	});

	it("follows the rows when they are reordered, and drops a drum whose row goes", _ {
		spec::SongFixture f = spec::make_kit_song();
		auto* kit = static_cast<Kit*>(f.instrument);
		GateDrum* a = spec::add_drum<GateDrum>(f);
		GateDrum* b = spec::add_drum<GateDrum>(f);
		GateDrum* c = spec::add_drum<GateDrum>(f);
		deluge::edits::Context ctx{*f.song, f.song->project};
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			deluge::edits::writes::move_kit_row(ctx, *kit, row_of(c), 0);
		}
		expect(walked(*kit)).to_equal(std::vector<Drum*>{c, a, b});
		expect(kit->index_of(a)).to_equal(std::optional<int32_t>{1});
		kit->removeDrum(b);
		expect(kit->drum(row_of(b))).to_be_null();
		expect(walked(*kit)).to_equal(std::vector<Drum*>{c, a});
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
		expect(seen).to_equal(std::vector<Drum*>{a, b, c});
	});

	it("skips a row whose drum is not built yet, and answers which drums it holds", _ {
		spec::SongFixture f = spec::make_kit_song();
		auto* kit = static_cast<Kit*>(f.instrument);
		GateDrum* a = spec::add_drum<GateDrum>(f);
		GateDrum* b = spec::add_drum<GateDrum>(f);
		deluge::edits::Context ctx{*f.song, f.song->project};
		{
			deluge::model::RecordOperation operation{f.song}; // the reconciler builds the drum at its end
			const deluge::project::LaneWriteScope seed1{deluge::project::LaneWrite::Fresh}; // the spec's seed
			const auto added = deluge::edits::writes::add_kit_row(
			    ctx, *kit, 1, deluge::project::DocDrum{.drum_type = DrumType::GATE});
			expect(added.has_value()).to_be_true();
			expect(kit->row_count()).to_equal(3);
			expect(kit->drum_at(1)).to_be_null();
			expect(walked(*kit)).to_equal(std::vector<Drum*>{a, b});
		}
		expect(walked(*kit).size()).to_equal(std::size_t{3});
		expect(kit->holds(a)).to_be_true();
		kit->addDrum(a); // a drum the kit holds already: nothing changes, and nothing keeps it as a drum whose row went
		expect(kit->holds(a)).to_be_true();
		expect(kit->pool().size()).to_equal(std::size_t{3});
		expect(f.song->live.drum_hibernation.holds(row_of(a))).to_be_false();
		GateDrum other;
		expect(kit->holds(&other)).to_be_false();
		expect(kit->holds(nullptr)).to_be_false();
	});

	it("walks a kit no song's list holds through its own rows", _ {
		spec::SongFixture f = spec::make_kit_song();
		ParamManagerForTimeline params;
		auto* loose = static_cast<Kit*>(StorageManager::createNewInstrument(OutputType::KIT, &params));
		auto* a = new (deluge::memory::alloc_fast(sizeof(GateDrum))) GateDrum();
		auto* b = new (deluge::memory::alloc_fast(sizeof(GateDrum))) GateDrum();
		loose->addDrum(a);
		loose->addDrum(b);
		expect(deluge::model::kit_record(*f.song, *loose)).to_be_null();
		expect(loose->rows_view()).to_equal(loose->own_rows());
		expect(walked(*loose)).to_equal(std::vector<Drum*>{a, b});
		void* memory = dynamic_cast<void*>(loose);
		loose->~Kit(); // it frees its drums
		deluge::memory::dealloc(memory);
	});

	it("marks the MIDI mapping index stale when the rows are reordered", _ {
		spec::SongFixture f = spec::make_kit_song();
		auto* kit = static_cast<Kit*>(f.instrument);
		(void)spec::add_drum<GateDrum>(f);
		GateDrum* b = spec::add_drum<GateDrum>(f);
		deluge::mapping_index_detail::mapping_index_stale.store(false);
		deluge::edits::Context ctx{*f.song, f.song->project};
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			deluge::edits::writes::move_kit_row(ctx, *kit, row_of(b), 0);
		}
		expect(deluge::mapping_index_detail::mapping_index_stale.load()).to_be_true();
	});
});

DELUGE_SPEC(kit_drums_spec, kit_drums)
