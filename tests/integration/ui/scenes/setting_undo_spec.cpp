/// @file
/// @brief A menu's setting write is an undo step: a run of turns on one setting is one step, its undo the versions of
/// the records the writes replaced.

#include "app/guest.h"
#include "app/hosts.h"
#include "definitions_cxx.hpp"
#include "effects/settings.h"
#include "effects/state.h"
#include "effects/words.h"
#include "instruments/classic/sound_state.h"
#include "instruments/classic/source_constants.h"
#include "integration/scenarios/drivers/driver.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/action/step_views.h"
#include "model/edits/edit.h"
#include "model/edits/kit_row_edits.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/set_setting.h"
#include "model/edits/setting_edit.h"
#include "model/fx/effects_owner.h"
#include "model/instrument/kit.h"
#include "model/project_bridge/slot_bridge.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "plugin/types/setting.h"
#include "plugin/types/sync.h"
#include "ports/host_ports.h"
#include "ports/ports.h"
#include "processing/sound/sound.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "project/capture_stores.h"
#include "project/captured_versions.h"
#include "project/containers.h"
#include "project/doc_output.h"
#include "project/fx_chain.h"
#include "project/instrument_slot.h"
#include "project/setting_group.h"
#include "project/topology/ids.h"
#include "support/menu_over_root_up.h"
#include "ui/controls/sink.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/bind/ports/sound_writes.h"
#include "ui/scenes/bind/ports/write_sink.h"
#include "ui/scenes/bind/target.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "support/dx_rig.h"
#include "support/slot_record.h"
#include "support/song_fixture.h"

#include "ui/scenes/root_kinds.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.instruments.classic.state;

import deluge.serialization.value;
namespace spec = deluge::ui::scenes::spec;
namespace bind = deluge::ui::scenes::bind;
using deluge::effects::DelayType;
using deluge::project::ChainAddress;
using deluge::project::SlotAddress;
using deluge::ui::scenes::spec::dx_rig::DxRig;

namespace {

/// A view as the root UI for the leg's life, and with @p menu a menu up over it, as a menu's write is made.
struct ViewUp {
	explicit ViewUp(bool menu = true) {
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
		if (menu) {
			(void)deluge::ui::scenes::spec::open_menu_over_root();
		}
	}
	~ViewUp() { deluge::app::take_down_uis(); }
	ViewUp(const ViewUp&) = delete;
	ViewUp& operator=(const ViewUp&) = delete;
	ViewUp(ViewUp&&) = delete;
	ViewUp& operator=(ViewUp&&) = delete;
};

/// @brief Runs a write; its undo is the versions of the records it writes.
class Run final : public deluge::edits::ReversibleEdit {
public:
	explicit Run(std::function<void(deluge::edits::Context&)> write) : write_{std::move(write)} {}
	std::expected<deluge::edits::Inverse, Error> apply(deluge::edits::Context& ctx) override {
		write_(ctx);
		return deluge::edits::Inverse{};
	}
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	std::function<void(deluge::edits::Context&)> write_;
};

/// @return The steps the history holds to undo.
std::size_t steps() {
	std::size_t count = 0;
	for (const Action* step = actionLogger.firstAction[BEFORE]; step != nullptr; step = step->nextAction) {
		count++;
	}
	return count;
}

bool undo() {
	return actionLogger.revert(BEFORE, false, false);
}

/// @brief The effect menu at @p path set to @p menu, for the sound or chain @p where names, through the app's sink.
bool effect_menu(const bind::Addresses& where, std::string_view path, int32_t menu) {
	return deluge::ports::host_ports().writes->write(
	    {.target = {.kind = bind::Target::Kind::EFFECT, .path = path}, .where = where, .menu_value = menu});
}

/// @return The menu value of @p word at the effect CHOICE row @p path.
int32_t menu_of(std::string_view path, std::string_view word) {
	const auto& row = *deluge::plugin::find_setting(deluge::effects::kEffectSettings, path);
	return deluge::plugin::to_menu(row, deluge::plugin::stored_value(row, word).value_or(0));
}

/// @brief The delay type menu set to @p word.
bool delay_type(const bind::Addresses& where, std::string_view word) {
	return effect_menu(where, "delay/type", menu_of("delay/type", word));
}

/// @return The effects of the sound at @p slot in @p song.
const deluge::effects::EffectStates& sound_effects(Song& song, SlotAddress slot) {
	return deluge::bridge::soundAt(song, slot)->effects();
}

/// @return The master chain's effects.
const deluge::effects::EffectStates& master_effects(Song& song) {
	return song.live.master_channel.effectsOwner()->effects();
}

/// @brief A synth song made current, with a view up, and no history: torn down in reverse.
struct SynthRig {
	spec::SongFixture f = spec::make_synth_song();
	Song* saved = currentSong;
	SlotAddress slot{SlotAddress::Kind::OUTPUT, *f.instrument->id()};
	bind::Addresses where{.slot = slot};
	SynthRig() {
		spec::make_current(f.song);
		actionLogger.deleteAllLogs();
	}
	~SynthRig() {
		actionLogger.deleteAllLogs();
		spec::make_current(saved);
	}
	SynthRig(const SynthRig&) = delete;
	SynthRig& operator=(const SynthRig&) = delete;
	SynthRig(SynthRig&&) = delete;
	SynthRig& operator=(SynthRig&&) = delete;
};

/// The bytes the step that changed it holds of a synth's record: the record and its instrument part.
constexpr std::size_t kSlotPartBytes =
    sizeof(deluge::project::DocOutput) + sizeof(std::optional<deluge::project::InstrumentSlot>);

} // namespace

// clang-format off
describe setting_undo("a menu's setting write as an undo step", ${
	it("undoes a menu's turn run on one setting in one step", _ {
		const ViewUp view;
		SynthRig r;
		const DelayType before = sound_effects(*r.f.song, r.slot).delay.type;
		const std::size_t steps_before = steps();
		expect(delay_type(r.where, "digital")).to_be_true();
		expect(delay_type(r.where, "analog")).to_be_true();
		expect(sound_effects(*r.f.song, r.slot).delay.type).to_equal(DelayType::Analog);
		expect(steps() - steps_before).to_equal(std::size_t{1});
		expect(undo()).to_be_true();
		expect(sound_effects(*r.f.song, r.slot).delay.type).to_equal(before);
	});

	it("starts a step for a turn on another setting", _ {
		const ViewUp view;
		SynthRig r;
		const bool ping_pong = sound_effects(*r.f.song, r.slot).delay.ping_pong;
		const std::size_t steps_before = steps();
		expect(delay_type(r.where, "digital")).to_be_true();
		expect(effect_menu(r.where, "delay/pingPong", ping_pong ? 0 : 1)).to_be_true();
		expect(steps() - steps_before).to_equal(std::size_t{2});
		expect(undo()).to_be_true();
		expect(sound_effects(*r.f.song, r.slot).delay.ping_pong).to_equal(ping_pong);
		expect(sound_effects(*r.f.song, r.slot).delay.type).to_equal(DelayType::Digital);
	});

	it("undoes a setting and its partner path together", _ {
		const ViewUp view;
		SynthRig r;
		const deluge::effects::DelayState before = sound_effects(*r.f.song, r.slot).delay;
		const auto& row = *deluge::plugin::find_setting(deluge::effects::kEffectSettings, "delay/syncLevel");
		// A menu value whose level and type both differ from the delay's
		int32_t menu = -1;
		for (int32_t m = 0; m < 64 && menu < 0; m++) {
			const auto stored = deluge::plugin::from_menu(row, m);
			if (stored && stored->second != 0 && stored->first != deluge::plugin::index_of(before.sync_level)) {
				menu = m;
			}
		}
		expect(menu).to_be_greater_than(-1);
		const std::size_t steps_before = steps();
		expect(effect_menu(r.where, "delay/syncLevel", menu)).to_be_true();
		expect(sound_effects(*r.f.song, r.slot).delay.sync_type).not_().to_equal(before.sync_type);
		expect(steps() - steps_before).to_equal(std::size_t{1});
		expect(undo()).to_be_true();
		expect(sound_effects(*r.f.song, r.slot).delay).to_equal(before);
	});

	it("undoes a kit row's engine setting and an effect setting on the master chain", _ {
		const ViewUp view;
		spec::SongFixture f = spec::make_kit_song();
		Song* const saved = currentSong;
		spec::make_current(f.song);
		auto* drum = spec::add_drum<SoundDrum>(f);
		actionLogger.deleteAllLogs();
		const SlotAddress row{SlotAddress::Kind::DRUM, *drum->id()};
		const DelayType row_before = sound_effects(*f.song, row).delay.type;
		const DelayType master_before = master_effects(*f.song).delay.type;
		expect(delay_type({.slot = row}, "digital")).to_be_true();
		expect(delay_type({.chain = ChainAddress{ChainAddress::Kind::SONG, 0}}, "analog")).to_be_true();
		expect(master_effects(*f.song).delay.type).to_equal(DelayType::Analog);
		expect(undo()).to_be_true();
		expect(master_effects(*f.song).delay.type).to_equal(master_before);
		expect(sound_effects(*f.song, row).delay.type).to_equal(DelayType::Digital);
		expect(undo()).to_be_true();
		expect(sound_effects(*f.song, row).delay.type).to_equal(row_before);
		actionLogger.deleteAllLogs();
		spec::make_current(saved);
	});

	it("undoes a DX patch and a sample's ranges", _ {
		const ViewUp view;
		DxRig r;
		actionLogger.deleteAllLogs();
		const deluge::instruments::classic::DxPatchState before = r.sound->dx7Patch.state().value();
		deluge::instruments::classic::DxPatchState want = before;
		want.params[0] = static_cast<uint8_t>(before.params[0] + 1);
		expect(deluge::ports::host_ports().sound_writes->write_dx_patch(r.slot(), want)).to_be_true();
		expect(r.sound->dx7Patch.state()).to_equal(std::optional{want});
		expect(undo()).to_be_true();
		expect(r.sound->dx7Patch.state()).to_equal(std::optional{before});

		SynthRig s;
		auto& sound = *static_cast<SoundInstrument*>(s.f.instrument);
		deluge::edits::settingFor(sound, "osc1/type", deluge::serialization::Value::make_text("sample"));
		(void)sound.getOrCreateFirstRange(0);
		deluge::edits::recordRanges(sound, 0);
		actionLogger.deleteAllLogs();
		std::vector<deluge::instruments::classic::state::SourceRange> ranges = spec::first_ranges(s.slot);
		const uint64_t end = ranges[0].zone.end;
		ranges[0].zone.end = end + 1000;
		expect(deluge::ports::host_ports().sound_writes->write_ranges(s.slot, 0, ranges, {})).to_be_true();
		expect(spec::first_ranges(s.slot)[0].zone.end).to_equal(end + 1000);
		expect(undo()).to_be_true();
		expect(spec::first_ranges(s.slot)[0].zone.end).to_equal(end);
	});

	it("undoes a setting edited before a save", _ {
		const ViewUp view;
		SynthRig r;
		const DelayType before = sound_effects(*r.f.song, r.slot).delay.type;
		expect(delay_type(r.where, "digital")).to_be_true();
		std::vector<char> buffer(1u << 20);
		expect(deluge::scenarios::driver::saveSongCapture(*r.f.song, buffer.data(), buffer.size())).to_be_greater_than(0L);
		expect(undo()).to_be_true();
		expect(sound_effects(*r.f.song, r.slot).delay.type).to_equal(before);
	});

	it("undoes a kit row's setting after the row comes back", _ {
		const ViewUp view{false}; // the row's gesture is the root view's: the menu is up for the setting alone
		spec::SongFixture f = spec::make_kit_song();
		Song* const saved = currentSong;
		spec::make_current(f.song);
		auto* drum = spec::add_drum<SoundDrum>(f);
		actionLogger.deleteAllLogs();
		auto& kit = static_cast<Kit&>(*f.instrument);
		const uint32_t id = *drum->id();
		const SlotAddress row{SlotAddress::Kind::DRUM, id};
		const DelayType before = sound_effects(*f.song, row).delay.type;
		{
			expect(deluge::ui::scenes::spec::open_menu_over_root()).to_be_true();
			expect(delay_type({.slot = row}, "digital")).to_be_true();
			deluge::app::guest().close_now();
		}
		Run remove{[&](deluge::edits::Context& ctx) {
			deluge::edits::writes::remove_kit_row(ctx, kit, deluge::project::KitRowId{id});
		}};
		deluge::edits::Context ctx{*f.song, f.song->project};
		expect(deluge::edits::apply(ctx, remove,
		                            deluge::edits::StepOpening{.type = ActionType::KIT_ROW_EDIT,
		                                                       .addition = ActionAddition::NOT_ALLOWED}))
		    .to_equal(Error::NONE);
		expect(kit.drumWithId(id)).to_be_null();
		expect(undo()).to_be_true();
		expect(kit.drumWithId(id)).not_().to_be_null();
		expect(undo()).to_be_true();
		expect(sound_effects(*f.song, row).delay.type).to_equal(before);
		actionLogger.deleteAllLogs();
		spec::make_current(saved);
	});

	it("records a step for a setting write with no menu up, as a knob's push makes", _ {
		const ViewUp view{false};
		SynthRig r;
		const DelayType before = sound_effects(*r.f.song, r.slot).delay.type;
		const std::size_t steps_before = steps();
		expect(delay_type(r.where, "digital")).to_be_true();
		expect(sound_effects(*r.f.song, r.slot).delay.type).to_equal(DelayType::Digital);
		expect(steps() - steps_before).to_equal(std::size_t{1});
		expect(undo()).to_be_true();
		expect(sound_effects(*r.f.song, r.slot).delay.type).to_equal(before);
	});

	it("undoes a knob's push on the master chain, then the menu's step before it", _ {
		const ViewUp view{false};
		SynthRig r;
		const bind::Addresses master{.chain = ChainAddress{ChainAddress::Kind::SONG, 0}};
		const DelayType before = master_effects(*r.f.song).delay.type;
		{
			expect(deluge::ui::scenes::spec::open_menu_over_root()).to_be_true();
			expect(delay_type(master, "analog")).to_be_true();
			deluge::app::guest().close_now();
			deluge::ports::host_ports().writes->end_run(); // as the menu's exit ends its run
		}
		expect(delay_type(master, "digital")).to_be_true(); // the knob's push, at the root
		expect(undo()).to_be_true();
		expect(master_effects(*r.f.song).delay.type).to_equal(DelayType::Analog);
		expect(undo()).to_be_true();
		expect(master_effects(*r.f.song).delay.type).to_equal(before);
	});

	it("undoes a mod FX type's push and the view it moves as one step", _ {
		const ViewUp view{false};
		SynthRig r;
		const ChainAddress master{ChainAddress::Kind::SONG, 0};
		const deluge::effects::ModFxType before = master_effects(*r.f.song).mod_fx.type;
		actionLogger.deleteAllLogs();
		deluge::ui::controls::Sink& sink = *deluge::ports::host_ports().controls_sink;
		expect(sink.write_effect(master, "modFXType", deluge::serialization::Value::make_text("flanger"))).to_be_true();
		expect(sink.chain_view(master, "modFXCurrentParam", "offset")).to_be_true(); // selection: no step of its own
		expect(steps()).to_equal(std::size_t{1});
		expect(undo()).to_be_true();
		expect(master_effects(*r.f.song).mod_fx.type).to_equal(before);
		expect(steps()).to_equal(std::size_t{0});
	});

	it("folds a menu's first range, a setup write, into the newest step", _ {
		const ViewUp view;
		SynthRig r;
		auto& sound = *static_cast<SoundInstrument*>(r.f.instrument);
		deluge::edits::settingFor(sound, "osc1/type", deluge::serialization::Value::make_text("sample"));
		(void)sound.getOrCreateFirstRange(0);
		deluge::edits::recordRanges(sound, 0);
		actionLogger.deleteAllLogs();
		const DelayType before = sound_effects(*r.f.song, r.slot).delay.type;
		const std::vector<deluge::instruments::classic::state::SourceRange> ranges_before = spec::first_ranges(r.slot);
		expect(delay_type(r.where, "digital")).to_be_true();
		const std::size_t steps_before = steps();
		std::vector<deluge::instruments::classic::state::SourceRange> ranges = ranges_before;
		ranges[0].zone.end += 1000;
		expect(deluge::ports::host_ports().sound_writes->write_ranges(
		           r.slot, 0, ranges, {.kind = bind::RangesCause::Kind::Setup}))
		    .to_be_true();
		expect(steps()).to_equal(steps_before);
		expect(undo()).to_be_true();
		expect(sound_effects(*r.f.song, r.slot).delay.type).to_equal(before);
		expect(spec::first_ranges(r.slot)[0].zone.end).to_equal(ranges_before[0].zone.end);
	});

	it("drops what there is to redo when a setup write folds with no step before it", _ {
		const ViewUp view;
		SynthRig r;
		auto& sound = *static_cast<SoundInstrument*>(r.f.instrument);
		deluge::edits::settingFor(sound, "osc1/type", deluge::serialization::Value::make_text("sample"));
		(void)sound.getOrCreateFirstRange(0);
		deluge::edits::recordRanges(sound, 0);
		actionLogger.deleteAllLogs();
		expect(delay_type(r.where, "digital")).to_be_true();
		expect(undo()).to_be_true();
		expect(actionLogger.firstAction[AFTER]).not_().to_be_null();
		std::vector<deluge::instruments::classic::state::SourceRange> ranges = spec::first_ranges(r.slot);
		ranges[0].zone.end += 1000;
		expect(deluge::ports::host_ports().sound_writes->write_ranges(
		           r.slot, 0, ranges, {.kind = bind::RangesCause::Kind::Setup}))
		    .to_be_true();
		// The redo would find the instrument's record changed behind it and be refused for good.
		expect(actionLogger.firstAction[AFTER]).to_be_null();
	});

	it("records an added range as a step of its own", _ {
		const ViewUp view;
		SynthRig r;
		auto& sound = *static_cast<SoundInstrument*>(r.f.instrument);
		deluge::edits::settingFor(sound, "osc1/type", deluge::serialization::Value::make_text("sample"));
		(void)sound.getOrCreateFirstRange(0);
		deluge::edits::recordRanges(sound, 0);
		actionLogger.deleteAllLogs();
		expect(delay_type(r.where, "digital")).to_be_true();
		const std::size_t ranges_before = spec::first_ranges(r.slot).size();
		expect(deluge::ports::host_ports().sound_writes->insert_range(r.slot, 0, 0, 60, std::nullopt))
		    .to_be_true();
		expect(spec::first_ranges(r.slot).size()).to_equal(ranges_before + 1);
		expect(undo()).to_be_true();
		expect(spec::first_ranges(r.slot).size()).to_equal(ranges_before);
		expect(sound_effects(*r.f.song, r.slot).delay.type).to_equal(DelayType::Digital);
	});

	it("opens a step for the song's swing interval, which drops what there was to redo", _ {
		const ViewUp view;
		SynthRig r;
		expect(delay_type(r.where, "digital")).to_be_true();
		expect(undo()).to_be_true();
		expect(actionLogger.firstAction[AFTER]).not_().to_be_null();
		const deluge::project::SettingAddress song{};
		const std::optional<deluge::serialization::Value> swing =
		    deluge::project::read_setting(r.f.song->project, song, "swingInterval");
		const int64_t interval = swing && swing->as_integer() == 4 ? 5 : 4;
		deluge::edits::SetSetting edit{song, "swingInterval", deluge::serialization::Value::make_integer(interval)};
		expect(deluge::ports::setting_applied(edit, deluge::ports::setting_run(std::string{"swing"})))
		    .to_be_true();
		expect(actionLogger.firstAction[AFTER]).to_be_null();
		expect(steps()).to_equal(std::size_t{1});
	});

	it("names a kit row as a setup write, with no step of its own", _ {
		const ViewUp view;
		spec::SongFixture f = spec::make_kit_song();
		Song* const saved = currentSong;
		spec::make_current(f.song);
		auto* drum = spec::add_drum<SoundDrum>(f);
		actionLogger.deleteAllLogs();
		const bind::Target name{
		    .kind = bind::Target::Kind::MODEL, .path = "name", .group = deluge::project::SettingGroupId::LANE};
		const bind::Addresses where{.lane = deluge::project::LaneAddress{.kit_id = *f.instrument->id(),
		                                                                 .drum_id = *drum->id()}};
		expect(deluge::ports::host_ports().writes->write_text(name, where, "REC1", bind::WriteCause::Setup))
		    .to_be_true();
		expect(steps()).to_equal(std::size_t{0});
		actionLogger.deleteAllLogs();
		spec::make_current(saved);
	});

	it("counts a setting step by the part it changed", _ {
		const ViewUp view;
		SynthRig r;
		const std::size_t held = actionLogger.undo_memory_bytes();
		expect(delay_type(r.where, "digital")).to_be_true();
		const std::size_t step_bytes = actionLogger.undo_memory_bytes() - held;
		// The UI's record of where the step was made counts with it
		const deluge::model::StepViews* const views = actionLogger.step_views();
		const std::size_t view_bytes =
		    views != nullptr ? views->memory_bytes(actionLogger.firstAction[BEFORE]->id) : std::size_t{0};
		// The instrument part's state is a copy of its own, which the step holds and counts
		expect(step_bytes).to_be_greater_than(sizeof(deluge::instruments::classic::SoundState));
		expect(step_bytes).to_be_less_than(sizeof(Action) + view_bytes + kSlotPartBytes
		                                   + sizeof(deluge::instruments::classic::SoundState) + 512
		                                   + sizeof(deluge::project::PairsOf<deluge::project::ClipFieldRecords>)
		                                   + sizeof(deluge::project::PairsOf<deluge::project::ClipPlaceRecords>)
		                                   + sizeof(deluge::project::model_vector<deluge::project::ClipId>)
		                                   + sizeof(deluge::project::PairsOf<deluge::project::SessionMacrosRecord>)
		                                   + sizeof(deluge::project::PairsOf<deluge::project::RowOrderRecords>)
		                                   + sizeof(deluge::project::PairsOf<deluge::project::ScaleRecord>)
		                                   + sizeof(deluge::project::PairsOf<deluge::project::TakeRecords>));
	});
});
// clang-format on

DELUGE_SPEC(setting_undo_spec, setting_undo)
