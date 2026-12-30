// A kit's drums are pooled by id and read in its rows' order: the pool finds a drum by its id, and the accessors walk
// the rows record, which a reorder of the rows reorders.

#include "definitions_cxx.hpp"
#include "instruments/classic/state_access.h"
#include "io/midi/mapping_index_stale.h"
#include "memory/heaps.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/drum/gate_drum.h"
#include "model/edits/edit.h"
#include "model/edits/kit_row_edits.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/setting_edit.h"
#include "model/instrument/drum_pool.h"
#include "model/instrument/kit.h"
#include "model/instrument/kit_reconciler.h"
#include "model/project_bridge/param_held.h"
#include "model/project_bridge/source_bridge.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/song/song.h"
#include "model/topology/topology_publication.h"
#include "model/topology/track_table.h"
#include "modulation/action/action_type.h"
#include "modulation/params/param_manager.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound_drum.h"
#include "project/doc_drum.h"
#include "project/drum_type.h"
#include "project/lane_write_scope.h"
#include "project/topology/ids.h"
#include "storage/multi_range/multisample_range.h"
#include "storage/storage_manager.h"
#include "support/current_song.h"

#include "support/song_fixture.h"

#include "support/printers/kit_rows_printer.h"
#include "support/printers/optional_printer.h"
#include "support/printers/sound_record_printer.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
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

/// @return @p kit's entry in the track table published now, or nullptr.
const deluge::model::TrackEntry* published_entry(spec::SongFixture& f, Kit& kit) {
	deluge::model::publish_tracks(*f.song);
	const deluge::model::TrackTable* table = deluge::model::tracks_table_of(*f.song);
	return table != nullptr ? table->find(kit) : nullptr;
}

/// @return @p entry's row ids as numbers, in order; none for a null entry.
std::vector<uint32_t> row_ids_of(const deluge::model::TrackEntry* entry) {
	std::vector<uint32_t> ids;
	if (entry != nullptr) {
		for (const deluge::project::KitRowId id : entry->row_ids) {
			ids.push_back(std::to_underlying(id));
		}
	}
	return ids;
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

	it("the render reads a kit's drums from the published table, a row added while it plays from the block after its pass", _ {
		spec::SongFixture f = spec::make_kit_song();
		auto* kit = static_cast<Kit*>(f.instrument);
		GateDrum* a = spec::add_drum<GateDrum>(f);
		deluge::edits::Context ctx{*f.song, f.song->project};
		deluge::edits::AddKitRow add{deluge::project::TrackId{kit->id().value_or(0)}, 99,
		                             deluge::project::DocDrum::with_identity({.drum_type = deluge::project::DrumType::GATE})};
		const Error applied = deluge::edits::apply(
		    ctx, add,
		    deluge::edits::StepOpening{.type = ActionType::KIT_ROW_EDIT, .addition = ActionAddition::NOT_ALLOWED});
		expect(static_cast<int>(applied)).to_equal(static_cast<int>(Error::NONE));
		Drum* added = kit->drum(add.id().value_or(deluge::project::KitRowId{0}));
		const deluge::model::TrackTable* table = deluge::model::tracks_table_of(*f.song);
		expect(table).not_().to_be_null();
		const deluge::model::TrackEntry* track = table != nullptr ? table->find(*kit) : nullptr;
		expect(track).not_().to_be_null();
		const std::vector<Drum*> published =
		    track != nullptr ? std::vector<Drum*>(track->rows.begin(), track->rows.end()) : std::vector<Drum*>{};
		const uint32_t reads_before = deluge::model::render_rows_view_reads();
		f.song->live.rows.settle(*f.song); // the pass end hands the table over, and the next block's top takes it
		std::vector<Drum*> rendered;
		{
			const deluge::memory::RenderBlock block;
			for (Drum* drum : kit->drums()) {
				rendered.push_back(drum);
			}
		}
		expect(rendered).to_equal(published);
		expect(rendered).to_contain(added);
		expect(rendered).to_contain(static_cast<Drum*>(a));
		expect(deluge::model::render_rows_view_reads() - reads_before).to_equal(0u);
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
			    ctx, *kit, 1, deluge::project::DocDrum::with_identity({.drum_type = DrumType::GATE}));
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

	it("keeps the zone a sample load gave a sound drum read before it joined the kit", _ {
		// A synth preset loaded into a kit row: read and its sample loaded with no song holding it, then added
		spec::SongFixture f = spec::make_kit_song();
		auto* kit = static_cast<Kit*>(f.instrument);
		auto* drum = spec::detail::place<SoundDrum>();
		ParamManagerForTimeline params;
		params.setupWithPatching();
		Sound::initParams(&params);
		drum->setupAsSample(&params);
		deluge::bridge::hold_params(drum, f.clip, &params, true);
		auto* range = static_cast<MultisampleRange*>(drum->getOrCreateFirstRange(0));
		range->sampleHolder.filePath = "SAMPLES/ROW.WAV";
		deluge::edits::recordRanges(*drum, 0); // as the preset's read leaves it: its end unset
		range->sampleHolder.endPos = 1000;     // the load's end, the sample's length, on the range alone
		kit->addDrum(drum, f.song);
		const std::vector<deluge::instruments::classic::state::SourceRange> held = deluge::bridge::rangesOf(drum->sourceResources[0]);
		expect(held.size()).to_equal(std::size_t{1});
		if (held.empty()) {
			return;
		}
		expect(held[0].zone.end).to_equal(uint64_t{1000});
		expect(held[0].file_path).to_equal(std::string{"SAMPLES/ROW.WAV"});
		expect(deluge::instruments::classic::source_ranges(drum->state(), deluge::instruments::classic::SourceId::A))
		    .to_equal(held);
	});

	it("keys a kit's published rows by their kit row ids", _ {
		spec::SongFixture f = spec::make_kit_song();
		auto* kit = static_cast<Kit*>(f.instrument);
		GateDrum* a = spec::add_drum<GateDrum>(f);
		GateDrum* b = spec::add_drum<GateDrum>(f);
		GateDrum* c = spec::add_drum<GateDrum>(f);
		const deluge::model::TrackEntry* entry = published_entry(f, *kit);
		expect(entry).not_().to_be_null();
		expect(row_ids_of(entry)).to_equal(std::vector<uint32_t>{std::to_underlying(row_of(a)),
		                                                         std::to_underlying(row_of(b)),
		                                                         std::to_underlying(row_of(c))});
	});

	it("finds a kit row's drum by its id after the rows are reordered", _ {
		spec::SongFixture f = spec::make_kit_song();
		auto* kit = static_cast<Kit*>(f.instrument);
		GateDrum* a = spec::add_drum<GateDrum>(f);
		(void)spec::add_drum<GateDrum>(f);
		(void)spec::add_drum<GateDrum>(f);
		deluge::edits::Context ctx{*f.song, f.song->project};
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			deluge::edits::writes::move_kit_row(ctx, *kit, row_of(a), 2);
		}
		const deluge::model::TrackEntry* entry = published_entry(f, *kit);
		expect(entry).not_().to_be_null();
		expect(entry != nullptr ? entry->drum_of(row_of(a)) : nullptr).to_equal(static_cast<Drum*>(a));
		expect(entry != nullptr ? entry->rows.back() : nullptr).to_equal(static_cast<Drum*>(a));
	});

	it("finds no drum for a kit row the table does not hold", _ {
		spec::SongFixture f = spec::make_kit_song();
		auto* kit = static_cast<Kit*>(f.instrument);
		(void)spec::add_drum<GateDrum>(f);
		const deluge::model::TrackEntry* entry = published_entry(f, *kit);
		expect(entry).not_().to_be_null();
		expect(entry != nullptr ? entry->drum_of(deluge::project::KitRowId{999}) : nullptr)
		    .to_equal(static_cast<Drum*>(nullptr));
	});

	it("hands a gate drum a removed row let go of to the retire list", _ {
		spec::SongFixture f = spec::make_kit_song();
		auto* kit = static_cast<Kit*>(f.instrument);
		GateDrum* a = spec::add_drum<GateDrum>(f);
		(void)spec::add_drum<GateDrum>(f);
		const deluge::project::KitRowId row = row_of(a);
		expect(published_entry(f, *kit)).not_().to_be_null();
		deluge::edits::Context ctx{*f.song, f.song->project};
		{
			deluge::model::RecordOperation operation{f.song}; // the drum is hibernated at its end
			const deluge::project::LaneWriteScope write{deluge::project::LaneWrite::Fresh};
			deluge::edits::writes::remove_kit_row(ctx, *kit, row);
		}
		expect(f.song->live.drum_hibernation.holds(row)).to_be_true();
		const std::size_t before = AudioEngine::retireHandovers();
		f.song->live.drum_hibernation.let_go(*f.song, row);
		expect(AudioEngine::retireHandovers()).to_equal(before + 1);
	});

	it("retires a drum the staged table names only once no table the render can take names it", _ {
		spec::SongFixture f = spec::make_kit_song();
		auto* kit = static_cast<Kit*>(f.instrument);
		(void)spec::add_drum<GateDrum>(f);
		deluge::test::make_current(f.song);
		f.song->live.rows.settle(*f.song);
		GateDrum* added = spec::add_drum<GateDrum>(f); // its table held at the operation's end
		deluge::bridge::refresh_topology_if_dirty(*f.song);
		(void)f.song->live.rows.publish(*f.song); // the pass end stages it; no block takes it
		expect(deluge::model::tracks_behind_newest()).to_be_true();
		const uint32_t named = deluge::model::topology_retired_while_named();
		const deluge::project::KitRowId row = row_of(added);
		deluge::edits::Context ctx{*f.song, f.song->project};
		{
			deluge::model::RecordOperation operation{f.song};
			const deluge::project::LaneWriteScope write{deluge::project::LaneWrite::Fresh};
			deluge::edits::writes::remove_kit_row(ctx, *kit, row);
		}
		f.song->live.drum_hibernation.let_go(*f.song, row);
		expect(deluge::model::topology_retired_while_named() - named).to_equal(0u);
		expect(deluge::model::published_tracks_name(added)).to_be_false();
		f.song->live.rows.settle(*f.song);
		deluge::test::make_current(nullptr);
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
