/// @file
/// @brief The engine finds its owner records by id, in its own song, and reads what each write leaves.

#include "definitions_cxx.hpp"
#include "effects/plugin.h"
#include "effects/state.h"
#include "instruments/classic/deluge_synth.h"
#include "instruments/classic/settings.h"
#include "instruments/classic/sound_state.h"
#include "instruments/classic/state_access.h"
#include "model/drum/gate_drum.h"
#include "model/drum/midi_drum.h"
#include "model/edits/edit.h"
#include "model/edits/set_effect_setting.h"
#include "model/edits/set_engine_setting.h"
#include "model/edits/write_recorder.h"
#include "model/instrument/kit.h"
#include "model/project_bridge/slot_bridge.h"
#include "model/song/song.h"
#include "plugin/state_handle.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "project/capture_stores.h"
#include "project/fx_chain.h"
#include "project/instrument_slot.h"
#include "project/lane_write_scope.h"
#include "project/shared.h"

#include <cstdint>
#include <string>
#include <utility>

#include "support/song_fixture.h"

#include "cppspec.hpp"

namespace spec = deluge::ui::scenes::spec;
namespace classic = deluge::instruments::classic;

namespace {

/// @return @p state's synth mode, as a setting word.
std::string mode_of(const classic::SoundState& state) {
	return classic::setting_value(state, "mode")->str();
}

/// @brief Whether @p chain's stutter is quantized, as its record holds it.
bool quantized_in(const deluge::project::FxChain& chain) {
	return chain.effects.as<deluge::effects::DelugeEffects>()->stutter.quantized;
}

/// @brief Sets the stutter of the chain @p address names free, by the Edit its menu makes.
Error set_stutter_free(Song& song, deluge::project::ChainAddress address) {
	deluge::edits::Context ctx{song, song.project};
	deluge::edits::SetEffectSetting edit{address, "stutter/quantized", deluge::serialization::Value::make_integer(0)};
	return deluge::edits::apply(ctx, edit);
}

} // namespace
using deluge::project::LaneWrite;
using deluge::project::LaneWriteScope;

// clang-format off
describe owner_records("the engine's owner records", ${
	it("resolves an output's record by its own song, not another song sharing the id", _ {
		spec::SongFixture a = spec::make_synth_song();
		spec::SongFixture b = spec::make_synth_song();
		expect(a.instrument->id()).to_equal(b.instrument->id(), "the two songs' first outputs share an id");
		{
			const LaneWriteScope scope{LaneWrite::Fresh}; // the record's own write, no step's
			a.instrument->writeDoc()->identity.write().name = "A";
			b.instrument->writeDoc()->identity.write().name = "B";
		}
		expect(std::pair{a.instrument->doc()->identity->name, b.instrument->doc()->identity->name})
		    .to_equal(std::pair{std::string{"A"}, std::string{"B"}});
		spec::make_current(nullptr);
	});

	it("an output or drum with no record reports none", _ {
		MIDIDrum* drum = spec::detail::place<MIDIDrum>();
		expect(drum->doc()).to_be_null();
	});

	it("a held drum record written gives the engine the new note", _ {
		spec::SongFixture f = spec::make_kit_song();
		MIDIDrum* drum = spec::add_drum<MIDIDrum>(f);
		const uint8_t before = drum->note();
		const auto held = f.song->project.drum_structure.version(*drum->id());
		{
			const LaneWriteScope scope{LaneWrite::Fresh}; // the record's own write, no step's
			drum->writeDoc()->identity.write().note = static_cast<uint8_t>(before + 1);
		}
		expect(std::pair{drum->note(), held->identity->note}).to_equal(std::pair{static_cast<uint8_t>(before + 1), before});
		spec::make_current(nullptr);
	});

	it("a held drum record written gives the engine the new channel", _ {
		spec::SongFixture f = spec::make_kit_song();
		GateDrum* drum = spec::add_drum<GateDrum>(f);
		const uint8_t before = drum->channel();
		const auto held = f.song->project.drum_structure.version(*drum->id());
		{
			const LaneWriteScope scope{LaneWrite::Fresh}; // the record's own write, no step's
			drum->writeDoc()->identity.write().channel = static_cast<uint8_t>(before + 1);
		}
		expect(std::pair{drum->channel(), held->identity->channel}).to_equal(std::pair{static_cast<uint8_t>(before + 1), before});
		spec::make_current(nullptr);
	});

	it("a synth's setting edit on a held output record reaches the sound", _ {
		spec::SongFixture f = spec::make_synth_song();
		auto& sound = *static_cast<SoundInstrument*>(f.instrument);
		const auto held = f.song->project.output_structure.version(*f.instrument->id());
		const std::string before = mode_of(sound.state());
		const deluge::project::SlotAddress slot{deluge::project::SlotAddress::Kind::OUTPUT, *f.instrument->id()};
		const auto value = classic::canonical_setting("mode", deluge::serialization::Value::make_text("ringmod"));
		deluge::edits::Context ctx{*f.song, f.song->project};
		deluge::edits::SetEngineSetting edit{slot, "mode", *value};
		expect(deluge::edits::apply(ctx, edit)).to_equal(Error::NONE);
		expect(std::pair{mode_of(sound.state()), mode_of(*held->instrument->state.as<classic::DelugeSynth>())})
		    .to_equal(std::pair{std::string{"ringmod"}, before});
		spec::make_current(nullptr);
	});

	it("an effect setting on a held kit chain reaches the kit", _ {
		spec::SongFixture f = spec::make_kit_song();
		auto* kit = static_cast<Kit*>(f.instrument);
		const auto held = f.song->project.output_structure.version(*kit->id());
		const deluge::project::ChainAddress address{.kind = deluge::project::ChainAddress::Kind::OUTPUT,
		                                            .id = *kit->id()};
		expect(set_stutter_free(*f.song, address)).to_equal(Error::NONE);
		expect(std::pair{kit->effectsOwner()->binding->renderEffects().stutter.quantized, quantized_in(*held->effects)})
		    .to_equal(std::pair{false, true});
		spec::make_current(nullptr);
	});

	it("the master chain's setting reaches the song", _ {
		spec::SongFixture f = spec::make_synth_song();
		const auto held = f.song->project.master_effects.version();
		expect(set_stutter_free(*f.song, {.kind = deluge::project::ChainAddress::Kind::SONG})).to_equal(Error::NONE);
		expect(std::pair{f.song->live.master_channel.effectsOwner()->binding->renderEffects().stutter.quantized,
		                 quantized_in(*held)})
		    .to_equal(std::pair{false, true});
		spec::make_current(nullptr);
	});

	it("a synth's setting edit on a held output record keeps its effects bound to the new record", _ {
		spec::SongFixture f = spec::make_synth_song();
		auto& sound = *static_cast<SoundInstrument*>(f.instrument);
		const auto held = f.song->project.output_structure.version(*f.instrument->id());
		const deluge::project::SlotAddress slot{deluge::project::SlotAddress::Kind::OUTPUT, *f.instrument->id()};
		const auto value = classic::canonical_setting("mode", deluge::serialization::Value::make_text("ringmod"));
		deluge::edits::Context ctx{*f.song, f.song->project};
		deluge::edits::SetEngineSetting edit{slot, "mode", *value};
		expect(deluge::edits::apply(ctx, edit)).to_equal(Error::NONE);
		expect(&sound.effects()).to_equal(&classic::sound_effects(sound.state()));
		spec::make_current(nullptr);
	});

	it("a sound whose slot holds another plugin's state plays its own", _ {
		spec::SongFixture f = spec::make_synth_song();
		auto& sound = *static_cast<SoundInstrument*>(f.instrument);
		const deluge::project::SlotAddress slot{deluge::project::SlotAddress::Kind::OUTPUT, *f.instrument->id()};
		{
			const LaneWriteScope scope{LaneWrite::Fresh};
			f.song->project.write_slot(slot, deluge::edits::recorder())->slot()->state = deluge::plugin::StateHandle{};
		}
		{
			const LaneWriteScope scope{LaneWrite::Fresh};
			classic::write_setting(sound.writeRecord().state(), "mode",
			                       deluge::serialization::Value::make_text("ringmod"));
		}
		expect(mode_of(sound.state())).to_equal(std::string{"ringmod"});
		spec::make_current(nullptr);
	});

	it("a sound whose held record goes takes its state back and leaves the held version as it was", _ {
		spec::SongFixture f = spec::make_synth_song();
		auto& sound = *static_cast<SoundInstrument*>(f.instrument);
		const auto held = f.song->project.output_structure.version(*f.instrument->id());
		sound.unbindSlot();
		expect(f.song->project.output_structure.version(*f.instrument->id()).get()).to_equal(held.get());
		expect(mode_of(sound.state())).to_equal(mode_of(*held->instrument->state.as<classic::DelugeSynth>()));
		spec::make_current(nullptr);
	});

	it("a drum adopted again with a record written behind its back plays the record's note", _ {
		spec::SongFixture f = spec::make_kit_song();
		MIDIDrum* drum = spec::add_drum<MIDIDrum>(f);
		const auto note = static_cast<uint8_t>(drum->note() + 1);
		{
			// A write the drum is told of before it lands, as a row no kit of the song's lists holds is never told
			const LaneWriteScope scope{LaneWrite::Undo};
			f.song->project.drum_structure.writable(*drum->id(), deluge::edits::sink<deluge::project::DrumRecords>(f.song->project))->identity.write().note = note;
		}
		f.song->adoptDrum(drum);
		expect(drum->note()).to_equal(note);
		spec::make_current(nullptr);
	});

	it("an outgoing song's kit row going leaves the current song's record of the same id", _ {
		spec::SongFixture a = spec::make_kit_song();
		MIDIDrum* outgoing = spec::add_drum<MIDIDrum>(a);
		spec::SongFixture b = spec::make_kit_song();
		MIDIDrum* current = spec::add_drum<MIDIDrum>(b);
		expect(outgoing->id()).to_equal(current->id(), "the two songs' rows share an id");
		{
			const LaneWriteScope scope{LaneWrite::Fresh}; // the record's own write, no step's
			current->writeDoc()->identity.write().name = "kept";
		}
		spec::make_current(b.song);
		a.song->removeDocDrum(outgoing);
		expect(a.song->project.drum_structure.find(*outgoing->id())).to_be_null();
		expect(b.song->project.drum_structure.find(*current->id())->identity->name).to_equal(std::string{"kept"});
		spec::make_current(nullptr);
	});

	it("a sound with no slot plays its own state", _ {
		SoundDrum* drum = spec::detail::place<SoundDrum>();
		classic::write_setting(drum->writeRecord().state(), "mode", deluge::serialization::Value::make_text("ringmod"));
		expect(mode_of(drum->state())).to_equal(std::string{"ringmod"});
		expect(deluge::bridge::slotAddressOf(*drum).has_value()).to_be_false();
	});
	it("a held output record's name write copies its name and shares its instrument", _ {
		spec::SongFixture f = spec::make_synth_song();
		const auto held = f.song->project.output_structure.version(*f.instrument->id());
		{
			const LaneWriteScope scope{LaneWrite::Fresh}; // the record's own write, no step's
			f.instrument->writeDoc()->identity.write().name = "renamed";
		}
		const deluge::project::DocOutput& now = *f.instrument->doc();
		expect(now.instrument.version().get()).to_equal(held->instrument.version().get());
		expect(now.identity.version().get()).not_().to_equal(held->identity.version().get());
		expect(std::pair{now.identity->name, held->identity->name == "renamed"})
		    .to_equal(std::pair{std::string{"renamed"}, false});
		spec::make_current(nullptr);
	});
});
// clang-format on

CPPSPEC_SPEC(owner_records)
