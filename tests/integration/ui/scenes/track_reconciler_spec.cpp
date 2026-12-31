/// @file
/// @brief The song's output list follows its records: a track the topology adds is listed at its place with the output
///        the pool keeps for it, a track it removes parks its output, the list takes the order record's order, and the
///        topology's refresh reads only devices, never the list's membership or order.

#include "memory/heaps.h"
#include "model/drum/gate_drum.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/track_edits.h"
#include "model/edits/write_recorder.h"
#include "model/instrument/kit.h"
#include "model/project_bridge/param_held.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/song/output_pool.h"
#include "model/song/song.h"
#include "model/song/track_reconciler.h"
#include "model/topology/track_table.h"
#include "processing/sound/sound_instrument.h"
#include "project/lane_write_scope.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"
#include "storage/storage_manager.h"
#include "support/song_fixture.h"

#include "definitions_cxx.hpp"
#include "project/capture_stores.h"
#include <cstdint>
#include <vector>

#include "cppspec.hpp"

namespace {

namespace fx = deluge::ui::scenes::spec;
using deluge::project::DeviceKind;
using deluge::project::LaneWrite;
using deluge::project::LaneWriteScope;
using deluge::project::Track;
using deluge::project::TrackId;

/// @return A clipless synth named @p name, with its params held, on no list.
SoundInstrument* make_synth(const char* name) {
	ParamManagerForTimeline params;
	auto* synth = static_cast<SoundInstrument*>(StorageManager::createNewInstrument(OutputType::SYNTH, &params));
	synth->dirPath = "SYNTHS";
	synth->name = name;
	synth->setupAsDefaultSynth(&params);
	deluge::bridge::hold_params(synth, nullptr, &params, true);
	return synth;
}

/// @brief A synth song (its synth S on a clip) with three clipless synths A, B and C listed after it; current.
struct Scope {
	fx::SongFixture song = fx::make_synth_song();
	Song* const saved = currentSong;
	SoundInstrument* a = make_synth("A");
	SoundInstrument* b = make_synth("B");
	SoundInstrument* c = make_synth("C");
	Scope() {
		song.song->addOutput(a, false);
		song.song->addOutput(b, false);
		song.song->addOutput(c, false);
		fx::make_current(song.song);
	}
	~Scope() { fx::make_current(saved); }
	Scope(const Scope&) = delete;
	Scope& operator=(const Scope&) = delete;

	[[nodiscard]] Song& s() const { return *song.song; }
	[[nodiscard]] deluge::project::Topology& topology() const { return song.song->project.topology; }
	[[nodiscard]] static TrackId id_of(const Output* output) { return TrackId{*output->id()}; }
};

/// @return @p song's listed outputs, in order.
std::vector<Output*> listed(const Song& song) {
	std::vector<Output*> out;
	for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		out.push_back(output);
	}
	return out;
}

/// @return @p song's track ids, in the topology's order.
std::vector<uint32_t> track_ids(const Song& song) {
	std::vector<uint32_t> out;
	for (const Track& track : song.project.topology.tracks()) {
		out.push_back(std::to_underlying(track.id));
	}
	return out;
}

} // namespace

// clang-format off
describe track_reconciler("the output list following the song's records", $ {
	it("parks a listed output whose track is removed", _ {
		Scope scope;
		{
			deluge::model::RecordOperation operation{scope.s()};
			const LaneWriteScope write{LaneWrite::Load};
			scope.topology().remove_track(Scope::id_of(scope.a), deluge::edits::sink<deluge::project::TrackRecords>(scope.s().project), deluge::edits::sink<deluge::project::TrackOrderRecord>(scope.s().project));
		}
		expect(listed(scope.s())).to_equal(std::vector<Output*>{scope.song.instrument, scope.b, scope.c});
		expect(scope.s().live.parked.find(Scope::id_of(scope.a))).to_equal(static_cast<Output*>(scope.a));
	});

	it("lists a parked output when its track is added at a place", _ {
		Scope scope;
		const TrackId a = Scope::id_of(scope.a);
		{
			deluge::model::RecordOperation operation{scope.s()};
			const LaneWriteScope write{LaneWrite::Load};
			scope.topology().remove_track(a, deluge::edits::sink<deluge::project::TrackRecords>(scope.s().project), deluge::edits::sink<deluge::project::TrackOrderRecord>(scope.s().project));
		}
		{
			deluge::model::RecordOperation operation{scope.s()};
			const LaneWriteScope write{LaneWrite::Load};
			(void)scope.topology().add_track(Track{.id = a, .device = {.kind = DeviceKind::SYNTH}, .instances = {}}, 0, deluge::edits::sink<deluge::project::TrackRecords>(scope.s().project), deluge::edits::sink<deluge::project::TrackOrderRecord>(scope.s().project));
		}
		expect(listed(scope.s())).to_equal(std::vector<Output*>{scope.a, scope.song.instrument, scope.b, scope.c});
		expect(scope.s().live.parked.find(a)).to_be_null();
	});

	it("reorders the list to the order record", _ {
		Scope scope;
		{
			deluge::model::RecordOperation operation{scope.s()};
			const LaneWriteScope write{LaneWrite::Load};
			scope.topology().move_track(Scope::id_of(scope.c), 0, deluge::edits::sink<deluge::project::TrackOrderRecord>(scope.s().project));
		}
		expect(listed(scope.s())).to_equal(std::vector<Output*>{scope.c, scope.song.instrument, scope.a, scope.b});
	});

	it("leaves the records' tracks alone when the mirror refreshes", _ {
		Scope scope;
		const std::vector<uint32_t> before = track_ids(scope.s());
		{
			const LaneWriteScope write{LaneWrite::Load};
			scope.topology().move_track(Scope::id_of(scope.c), 0, deluge::edits::sink<deluge::project::TrackOrderRecord>(scope.s().project));
		}
		deluge::bridge::refresh_topology(scope.s());
		expect(track_ids(scope.s()).front()).to_equal(std::to_underlying(Scope::id_of(scope.c)));
		expect(track_ids(scope.s()).size()).to_equal(before.size());
		{
			deluge::model::RecordOperation operation{scope.s()}; // the list follows
		}
		expect(listed(scope.s()).front()).to_equal(static_cast<Output*>(scope.c));
	});

	it("seeds a read song's tracks from its list", _ {
		Scope scope;
		Song& song = scope.s();
		{
			const LaneWriteScope write{LaneWrite::Load};
			for (const Output* output : listed(song)) {
				song.project.topology.remove_track(Scope::id_of(output), deluge::edits::sink<deluge::project::TrackRecords>(song.project), deluge::edits::sink<deluge::project::TrackOrderRecord>(song.project));
			}
		}
		expect(song.project.topology.track_count()).to_equal(std::size_t{0});
		deluge::bridge::seed_tracks_from_list(song);
		std::vector<uint32_t> ids;
		for (const Output* output : listed(song)) {
			ids.push_back(std::to_underlying(Scope::id_of(output)));
		}
		expect(track_ids(song)).to_equal(ids);
	});

	it("keeps a deleted kit's rows, the ones its track held, its own", _ {
		Scope scope;
		ParamManagerForTimeline params;
		auto* kit = static_cast<Kit*>(StorageManager::createNewInstrument(OutputType::KIT, &params));
		deluge::bridge::hold_params(kit, nullptr, &params, true);
		kit->editedByUser = true; // an edited kit stays parked when no step holds it
		kit->addDrum(new (deluge::memory::alloc_fast(sizeof(GateDrum))) GateDrum());
		scope.s().addOutput(kit, false);
		kit->addDrum(new (deluge::memory::alloc_fast(sizeof(GateDrum))) GateDrum()); // a row only the track's record holds
		expect(kit->rows_view().rows.size()).to_equal(std::size_t{2});
		deluge::edits::Context ctx{scope.s(), scope.s().project};
		deluge::edits::DeleteTrack remove{Scope::id_of(kit)};
		expect(deluge::edits::apply(ctx, remove, nullptr)).to_equal(Error::NONE);
		expect(scope.s().live.parked.find(Scope::id_of(kit))).to_equal(static_cast<Output*>(kit));
		if (scope.s().live.parked.find(Scope::id_of(kit)) == nullptr) {
			return; // let go of: nothing left to read
		}
		expect(kit->own_rows().rows.size()).to_equal(std::size_t{2});
	});

	it("lists a replacing instrument read with a parked output's id at its place, under an id of its own", _ {
		Scope scope;
		Song& song = scope.s();
		const TrackId parked = Scope::id_of(scope.c);
		scope.c->editedByUser = true; // an edited synth stays parked when no step holds it
		{
			deluge::model::RecordOperation operation{song};
			const LaneWriteScope write{LaneWrite::Load};
			scope.topology().remove_track(parked, deluge::edits::sink<deluge::project::TrackRecords>(scope.s().project), deluge::edits::sink<deluge::project::TrackOrderRecord>(scope.s().project));
		}
		// A preset file can name an id, which only a song's own outputs should: here the parked synth's
		SoundInstrument* replacement = make_synth("R");
		replacement->setId(std::to_underlying(parked));
		song.replaceInstrument(scope.a, replacement);
		expect(listed(song)).to_equal(std::vector<Output*>{scope.song.instrument, replacement, scope.b});
		expect(replacement->id()).not_().to_equal(std::optional<uint32_t>{std::to_underlying(parked)});
		expect(song.live.parked.find(parked)).to_equal(static_cast<Output*>(scope.c));
	});
});
// clang-format on

CPPSPEC_SPEC(track_reconciler)
