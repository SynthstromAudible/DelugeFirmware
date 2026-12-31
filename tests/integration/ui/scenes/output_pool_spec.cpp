/// @file
/// @brief The song's output pool: every output off the track list, newest first, the browser waking only one no
///        undo step holds, and an output's last hold giving it today's fate (an edited instrument stays, anything else
///        is deleted with its records).

#include "app/hosts.h"
#include "model/action/action_logger.h"
#include "model/drum/gate_drum.h"
#include "model/edits/edit.h"
#include "model/edits/kit_row_edits.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/write_recorder.h"
#include "model/fx/chain_params.h"
#include "model/instrument/kit.h"
#include "model/instrument/kit_reconciler.h"
#include "model/instrument/midi_instrument.h"
#include "model/project_bridge/param_held.h"
#include "model/song/output_pool.h"
#include "model/song/song.h"
#include "model/topology/track_table.h"
#include "modulation/action/action_type.h"
#include "processing/sound/sound_instrument.h"
#include "project/backed_params.h"
#include "project/lane_write_scope.h"
#include "project/param_address.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"
#include "storage/storage_manager.h"
#include "support/song_fixture.h"

#include "definitions_cxx.hpp"
#include "project/capture_stores.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

#include "ui/scenes/root_kinds.h"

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

/// A view as the root UI for the example's life: an undo step opens only with a view as the current UI.
struct ViewUp {
	ViewUp() { deluge::app::change_root(deluge::ui::scenes::root_kind::kSession); }
	~ViewUp() { deluge::app::take_down_uis(); }
	ViewUp(const ViewUp&) = delete;
	ViewUp& operator=(const ViewUp&) = delete;
	ViewUp(ViewUp&&) = delete;
	ViewUp& operator=(ViewUp&&) = delete;
};

/// @brief Erases the track @p id in an undo step of its own, its list following at the step's end.
void erase_in_step(Song& song, TrackId id) {
	class Erase final : public deluge::edits::ReversibleEdit {
	public:
		explicit Erase(TrackId id) : id_{id} {}
		std::expected<deluge::edits::Inverse, Error> apply(deluge::edits::Context& ctx) override {
			deluge::model::RecordOperation operation{ctx.song};
			ctx.model.topology.remove_track(id_, deluge::edits::sink<deluge::project::TrackRecords>(ctx.model),
			                                deluge::edits::sink<deluge::project::TrackOrderRecord>(ctx.model));
			return deluge::edits::Inverse{};
		}
		[[nodiscard]] bool versioned() const noexcept override { return true; }
		[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

	private:
		TrackId id_;
	};
	Erase erase{id};
	deluge::edits::Context ctx{song, song.project};
	(void)deluge::edits::apply(
	    ctx, erase, deluge::edits::StepOpening{.type = ActionType::MISC, .addition = ActionAddition::NOT_ALLOWED});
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
		scope.song.song->live.retains.tracks.retain(ids);
		expect(static_cast<Output*>(scope.song.song->getInstrumentFromPresetSlot(OutputType::SYNTH, 0, 0, "SYNT001",
		                                                                          "SYNTHS", true, false)))
		    .to_be_null();
		expect(parked(scope.pool())).to_equal(std::vector<Output*>{scope.sleeper});
		scope.song.song->live.retains.tracks.release(id);
		expect(scope.pool().find(id)).to_equal(static_cast<Output*>(scope.sleeper));
	});

	it("settles an unedited synth on its last release", _ {
		Scope scope{false};
		const TrackId id = scope.id_of(*scope.sleeper);
		const std::array ids{id};
		scope.song.song->live.retains.tracks.retain(ids);
		scope.song.song->live.retains.tracks.retain(ids);
		scope.song.song->live.retains.tracks.release(id);
		expect(scope.pool().find(id)).to_equal(static_cast<Output*>(scope.sleeper));
		scope.song.song->live.retains.tracks.release(id);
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
		scope.song.song->live.retains.tracks.retain(ids);
		scope.song.song->live.retains.tracks.release(id);
		expect(scope.pool().find(id)).to_be_null();
		expect(scope.song.song->live.drum_hibernation.holds(row)).to_be_false();
	});

	it("never offers the browser an output a step holds, and offers it again once the step goes", _ {
		Scope scope;
		Song& song = *scope.song.song;
		const ViewUp view;
		actionLogger.deleteAllLogs();
		SoundInstrument* held = Scope::make_synth("SYNT003");
		held->editedByUser = true;
		song.addOutput(held, false);
		const TrackId id = scope.id_of(*held);
		erase_in_step(song, id);
		expect(scope.pool().find(id)).to_equal(static_cast<Output*>(held));
		expect(static_cast<Output*>(
		           song.getInstrumentFromPresetSlot(OutputType::SYNTH, 0, 0, "SYNT003", "SYNTHS", true, false)))
		    .to_be_null();
		actionLogger.deleteAllLogs();
		expect(static_cast<Output*>(
		           song.getInstrumentFromPresetSlot(OutputType::SYNTH, 0, 0, "SYNT003", "SYNTHS", true, false)))
		    .to_equal(static_cast<Output*>(held));
	});

	it("lets go of a held kit and its drums when the budget drops its step", _ {
		Scope scope;
		Song& song = *scope.song.song;
		const ViewUp view;
		actionLogger.deleteAllLogs();
		ParamManagerForTimeline params;
		params.setupUnpatched();
		deluge::model::initGlobalParams(&params);
		auto* kit = static_cast<Kit*>(StorageManager::createNewInstrument(OutputType::KIT, &params));
		deluge::bridge::hold_params(kit, nullptr, &params, true);
		song.addOutput(kit, false);
		auto* drum = fx::detail::place<GateDrum>();
		kit->addDrum(drum);
		const TrackId id = scope.id_of(*kit);
		erase_in_step(song, id);
		expect(scope.pool().find(id)).to_equal(static_cast<Output*>(kit));
		const uint32_t drum_id = drum->id().value_or(0);
		actionLogger.deleteAllLogs();
		expect(scope.pool().find(id)).to_be_null();
		expect(song.project.output_structure.find(std::to_underlying(id))).to_be_null();
		expect(song.live.drum_hibernation.holds(deluge::project::KitRowId{drum_id})).to_be_false();
	});

	it("lets go of a kit's hibernated row and every hold on it when the budget drops the steps", _ {
		Scope scope;
		Song& song = *scope.song.song;
		const ViewUp view;
		actionLogger.deleteAllLogs();
		ParamManagerForTimeline params;
		params.setupUnpatched();
		deluge::model::initGlobalParams(&params);
		auto* kit = static_cast<Kit*>(StorageManager::createNewInstrument(OutputType::KIT, &params));
		deluge::bridge::hold_params(kit, nullptr, &params, true);
		song.addOutput(kit, false);
		auto* removed = fx::detail::place<GateDrum>();
		kit->addDrum(removed);
		kit->addDrum(fx::detail::place<GateDrum>());
		SoundInstrument* other = Scope::make_synth("SYNT003");
		song.addOutput(other, false);
		const TrackId id = scope.id_of(*kit);
		const deluge::project::KitRowId row{removed->id().value_or(0)};
		deluge::edits::RemoveKitRow remove{id, row};
		deluge::edits::Context ctx{song, song.project};
		expect(deluge::edits::apply(ctx, remove,
		                            deluge::edits::StepOpening{.type = ActionType::MISC,
		                                                       .addition = ActionAddition::NOT_ALLOWED}))
		    .to_equal(Error::NONE);
		expect(song.live.retains.drums.retained(row)).to_be_true();
		erase_in_step(song, id);                // the kit's track, a second step
		erase_in_step(song, scope.id_of(*other)); // a third, newest: the budget keeps it
		actionLogger.set_budget_for_test(1);
		actionLogger.enforce_budget();
		actionLogger.reset_budget_for_test();
		expect(scope.pool().find(id)).to_be_null();
		expect(song.live.drum_hibernation.holds(row)).to_be_false();
		expect(song.live.retains.drums.retained(row)).to_be_false();
	});

	it("keeps a handed-in output whose last hold goes, and parks it at its operation's end", _ {
		Scope scope;
		Song& song = *scope.song.song;
		SoundInstrument* loose = Scope::make_synth("SYNT004");
		loose->setId(777);
		const TrackId id{777};
		scope.pool().hand_in(*loose);
		const std::array ids{id};
		scope.song.song->live.retains.tracks.retain(ids);
		song.live.retains.tracks.release(id);
		expect(scope.pool().find(id)).to_equal(static_cast<Output*>(loose));
		expect(scope.pool().has(*loose)).to_be_true();
		scope.pool().park_handed_in(song);
		expect(scope.pool().is_parked(*loose)).to_be_true();
	});

	it("lets go of every parked output when the song goes, held ones too", _ {
		Scope scope;
		const TrackId id = scope.id_of(*scope.sleeper);
		const std::array ids{id};
		scope.song.song->live.retains.tracks.retain(ids);
		scope.pool().let_go_all(*scope.song.song);
		expect(parked(scope.pool()).empty()).to_be_true();
		expect(scope.pool().find(id)).to_be_null();
	});

	it("counts a parked synth's object and state", _ {
		Scope scope;
		to_be_at_least(expect(scope.pool().memory_bytes(scope.id_of(*scope.sleeper))), sizeof(SoundInstrument));
		expect(scope.pool().memory_bytes(TrackId{999})).to_equal(std::size_t{0});
	});

	it("lets go of a parked edited synth's param managers by name as a lifetime write, which no step holds", _ {
		Scope scope;
		const deluge::project::OwnerId owner = deluge::project::OwnerId::instrument(*scope.sleeper->id());
		actionLogger.deleteAllLogs();
		deluge::project::reset_unscoped_record_writes();
		deluge::project::reset_unheld_record_edits();
		scope.pool().let_go_named(*scope.song.song, OutputType::SYNTH, "SYNT001");
		expect(std::tuple{deluge::project::unscoped_record_writes(), deluge::project::unheld_record_edits(),
		                  scope.song.song->project.backed_params.holds_owner(owner)})
		    .to_equal(std::tuple{uint32_t{0}, uint32_t{0}, false});
	});
});
// clang-format on

CPPSPEC_SPEC(output_pool)
