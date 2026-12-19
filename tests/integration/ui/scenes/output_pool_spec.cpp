/// @file
/// @brief The song's output pool: every output off the track list, newest first, the browser waking only one no
///        undo step holds, and an output's last hold giving it today's fate (an edited instrument stays, anything else
///        is deleted with its records).

#include "model/drum/gate_drum.h"
#include "model/edits/edit.h"
#include "model/edits/kit_row_edits.h"
#include "model/fx/chain_params.h"
#include "model/instrument/kit.h"
#include "model/instrument/kit_reconciler.h"
#include "model/instrument/midi_instrument.h"
#include "model/project_bridge/param_held.h"
#include "model/song/output_pool.h"
#include "model/song/song.h"
#include "model/topology/track_table.h"
#include "processing/sound/sound_instrument.h"
#include "project/lane_write_scope.h"
#include "project/topology/ids.h"
#include "storage/storage_manager.h"
#include "support/song_fixture.h"

#include "definitions_cxx.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

#include "cppspec.hpp"
#include "support/matchers/value_matchers.h"

namespace {

namespace fx = deluge::ui::scenes::spec;
using deluge::project::TrackId;

/// @brief A synth song with a second synth named @p name, made, listed and then parked through the song's
///        hibernation; current for the example.
struct Scope {
	fx::SongFixture song = fx::make_synth_song();
	Song* const saved = currentSong;
	SoundInstrument* sleeper = nullptr;
	explicit Scope(bool edited = true) {
		sleeper = make_synth("SYNT001");
		sleeper->editedByUser = edited;
		song.song->addOutput(sleeper);
		song.song->moveInstrumentToHibernationList(sleeper);
		fx::make_current(song.song);
	}
	~Scope() { fx::make_current(saved); }
	Scope(const Scope&) = delete;
	Scope& operator=(const Scope&) = delete;

	/// @return A synth named @p name in SYNTHS, with its params held, on no list.
	static SoundInstrument* make_synth(const char* name) {
		ParamManagerForTimeline params;
		auto* synth = static_cast<SoundInstrument*>(StorageManager::createNewInstrument(OutputType::SYNTH, &params));
		synth->dirPath = "SYNTHS";
		synth->name = name;
		synth->setupAsDefaultSynth(&params);
		deluge::bridge::hold_params(synth, nullptr, &params, true);
		return synth;
	}

	[[nodiscard]] deluge::model::OutputPool& pool() const { return song.song->live.parked; }
	[[nodiscard]] TrackId id_of(const Output& output) const { return TrackId{*output.id()}; }
};

/// @return @p pool's parked outputs, newest first.
std::vector<Output*> parked(const deluge::model::OutputPool& pool) {
	std::vector<Output*> out;
	for (Output* output : pool.parked()) {
		out.push_back(output);
	}
	return out;
}

} // namespace

// clang-format off
describe output_pool("the song's pool of outputs off its track list", $ {
	it("parks an edited synth newest first and wakes it by its slot", _ {
		Scope scope;
		SoundInstrument* other = Scope::make_synth("SYNT002");
		other->editedByUser = true;
		scope.song.song->addOutput(other);
		scope.song.song->moveInstrumentToHibernationList(other);
		expect(parked(scope.pool())).to_equal(std::vector<Output*>{other, scope.sleeper});
		Instrument* woken =
		    scope.song.song->getInstrumentFromPresetSlot(OutputType::SYNTH, 0, 0, "SYNT001", "SYNTHS", true, false);
		expect(static_cast<Output*>(woken)).to_equal(static_cast<Output*>(scope.sleeper));
	});

	it("keeps one spare MIDI instrument", _ {
		Scope scope;
		auto* first = static_cast<MIDIInstrument*>(StorageManager::createNewNonAudioInstrument(OutputType::MIDI_OUT, 1, -1));
		auto* second = static_cast<MIDIInstrument*>(StorageManager::createNewNonAudioInstrument(OutputType::MIDI_OUT, 2, -1));
		first->editedByUser = true;
		second->editedByUser = true;
		scope.song.song->addOutput(first);
		scope.song.song->addOutput(second);
		scope.song.song->moveInstrumentToHibernationList(first);
		scope.song.song->moveInstrumentToHibernationList(second);
		const deluge::project::LaneWriteScope write{deluge::project::LaneWrite::Fresh}; // the taker's channel write
		MIDIInstrument* taken = scope.song.song->grabHibernatingMIDIInstrument(5, -1);
		expect(static_cast<Output*>(taken)).to_equal(static_cast<Output*>(second));
		expect(taken->getChannel()).to_equal(5);
		expect(static_cast<Output*>(scope.song.song->grabHibernatingMIDIInstrument(6, -1))).to_be_null();
		scope.song.song->addOutput(taken);
	});

	it("hides a held output from the browser", _ {
		Scope scope;
		const TrackId id = scope.id_of(*scope.sleeper);
		const std::array ids{id};
		scope.pool().hold(ids);
		expect(static_cast<Output*>(scope.song.song->getInstrumentFromPresetSlot(OutputType::SYNTH, 0, 0, "SYNT001",
		                                                                          "SYNTHS", true, false)))
		    .to_be_null();
		expect(parked(scope.pool())).to_equal(std::vector<Output*>{scope.sleeper});
		scope.pool().release(*scope.song.song, id);
		expect(scope.pool().find(id)).to_equal(static_cast<Output*>(scope.sleeper));
	});

	it("settles an unedited synth on its last release", _ {
		Scope scope{false};
		const TrackId id = scope.id_of(*scope.sleeper);
		const std::array ids{id};
		scope.pool().hold(ids);
		scope.pool().hold(ids);
		scope.pool().release(*scope.song.song, id);
		expect(scope.pool().find(id)).to_equal(static_cast<Output*>(scope.sleeper));
		scope.pool().release(*scope.song.song, id);
		expect(scope.pool().find(id)).to_be_null();
		expect(scope.song.song->project.output_structure.find(std::to_underlying(id))).to_be_null();
	});

	it("settles a kit with its parked drums", _ {
		Scope scope;
		ParamManagerForTimeline params;
		params.setupUnpatched();
		deluge::model::initGlobalParams(&params);
		auto* kit = static_cast<Kit*>(StorageManager::createNewInstrument(OutputType::KIT, &params));
		deluge::bridge::hold_params(kit, nullptr, &params, true);
		scope.song.song->addOutput(kit);
		auto* drum = fx::detail::place<GateDrum>();
		kit->addDrum(drum);
		const deluge::project::KitRowId row{drum->id().value_or(0)};
		deluge::edits::Context ctx{*scope.song.song, scope.song.song->project};
		{
			deluge::model::RecordOperation operation{scope.song.song}; // the drum is hibernated at its end
			const deluge::project::LaneWriteScope write{deluge::project::LaneWrite::Fresh};
			deluge::edits::writes::remove_kit_row(ctx, *kit, row);
		}
		expect(scope.song.song->live.drum_hibernation.holds(row)).to_be_true();
		{
			const deluge::project::LaneWriteScope write{deluge::project::LaneWrite::Fresh}; // its rows leave the track
			scope.song.song->moveInstrumentToHibernationList(kit);
		}
		const TrackId id = scope.id_of(*kit);
		const std::array ids{id};
		scope.pool().hold(ids);
		scope.pool().release(*scope.song.song, id);
		expect(scope.pool().find(id)).to_be_null();
		expect(scope.song.song->live.drum_hibernation.holds(row)).to_be_false();
	});

	it("counts a parked synth's object and state", _ {
		Scope scope;
		to_be_at_least(expect(scope.pool().memory_bytes(scope.id_of(*scope.sleeper))), sizeof(SoundInstrument));
		expect(scope.pool().memory_bytes(TrackId{999})).to_equal(std::size_t{0});
	});
});
// clang-format on

CPPSPEC_SPEC(output_pool)
