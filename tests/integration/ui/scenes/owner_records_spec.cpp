/// @file
/// @brief The engine finds its owner records by id, in its own song, and reads what each write leaves.

#include "instruments/classic/settings.h"
#include "model/drum/gate_drum.h"
#include "model/drum/midi_drum.h"
#include "model/edits/edit.h"
#include "model/edits/set_engine_setting.h"
#include "model/project_bridge/slot_bridge.h"
#include "model/song/song.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "project/lane_write_scope.h"
#include "project/shared.h"

#include <string>
#include <utility>

#include "support/song_fixture.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace spec = deluge::ui::scenes::spec;
namespace classic = deluge::instruments::classic;

namespace {

/// @return @p state's synth mode, as a setting word.
std::string mode_of(const classic::SoundState& state) {
	return classic::setting_value(state, "mode")->str();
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
			const LaneWriteScope scope{LaneWrite::Edit};
			a.instrument->writeDoc()->name = "A";
			b.instrument->writeDoc()->name = "B";
		}
		expect(std::pair{a.instrument->doc()->name, b.instrument->doc()->name})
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
			const LaneWriteScope scope{LaneWrite::Edit};
			drum->writeDoc()->note = static_cast<uint8_t>(before + 1);
		}
		expect(std::pair{drum->note(), held->note}).to_equal(std::pair{static_cast<uint8_t>(before + 1), before});
		spec::make_current(nullptr);
	});

	it("a held drum record written gives the engine the new channel", _ {
		spec::SongFixture f = spec::make_kit_song();
		GateDrum* drum = spec::add_drum<GateDrum>(f);
		const uint8_t before = drum->channel();
		const auto held = f.song->project.drum_structure.version(*drum->id());
		{
			const LaneWriteScope scope{LaneWrite::Edit};
			drum->writeDoc()->channel = static_cast<uint8_t>(before + 1);
		}
		expect(std::pair{drum->channel(), held->channel}).to_equal(std::pair{static_cast<uint8_t>(before + 1), before});
		spec::make_current(nullptr);
	});

	it("a synth's setting edit on a held output record reaches the sound", _ {
		spec::SongFixture f = spec::make_synth_song();
		auto& sound = *static_cast<SoundInstrument*>(f.instrument);
		const auto held = f.song->project.output_structure.version(*f.instrument->id());
		const std::string before = mode_of(sound.state());
		const deluge::project::SlotAddress slot{deluge::project::SlotAddress::Kind::OUTPUT, *f.instrument->id()};
		const auto value = classic::canonical_setting("mode", deluge::serialization::Value::makeScalar("ringmod"));
		deluge::edits::Context ctx{*f.song, f.song->project};
		deluge::edits::SetEngineSetting edit{slot, "mode", *value};
		expect(deluge::edits::apply(ctx, edit)).to_equal(Error::NONE);
		expect(std::pair{mode_of(sound.state()), mode_of(*held->instrument->state.as<classic::DelugeSynth>())})
		    .to_equal(std::pair{std::string{"ringmod"}, before});
		spec::make_current(nullptr);
	});

	it("a sound with no slot plays its own state", _ {
		SoundDrum* drum = spec::detail::place<SoundDrum>();
		classic::write_setting(drum->writeRecord().state(), "mode", deluge::serialization::Value::makeScalar("ringmod"));
		expect(mode_of(drum->state())).to_equal(std::string{"ringmod"});
		expect(deluge::bridge::slotAddressOf(*drum).has_value()).to_be_false();
	});
});
// clang-format on

CPPSPEC_SPEC(owner_records)
